#include "zigbee.h"
#include "zb_endpoint.h"
#include "esp_log.h"
#include "esp_zigbee_core.h"
#include "aps/esp_zigbee_aps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "zb_network.h"
#include <stdatomic.h>
#include <string.h>

#define ONOFF ESP_ZB_ZCL_CLUSTER_ID_ON_OFF
#define LEVEL ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL
#define COLOR ESP_ZB_ZCL_CLUSTER_ID_COLOR_CONTROL
#define A_POWER ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID
#define A_LEVEL ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID
#define A_TEMP ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_ID
#define SERVER ESP_ZB_ZCL_CLUSTER_SERVER_ROLE

static const char *TAG = "LAMP_ZB";
static QueueHandle_t requested;
static QueueHandle_t bar_requested; // NULL when only the chandelier is configured.
static light_state_t target; // Accessed by the stack or with the Zigbee lock held.
static light_state_t bar_target;
static uint8_t local_write; // Endpoint whose local ZCL write must not be echoed.
static bridge_intent_t intent;
static int64_t intent_until;
static uint8_t evening_goal;
static int64_t evening_until;
static atomic_bool power_seen;
static atomic_bool bar_seen;
static atomic_uint bar_limit;
static int64_t bar_power_until, bar_level_until;
static bool power_waiting;
static int64_t power_echo_until;

bool bridge_take_power_request(void)
{
    return atomic_exchange(&power_seen, false);
}

bool bridge_bar_seen(void)
{
    return atomic_load(&bar_seen);
}

uint8_t bridge_bar_take_limit(void)
{
    unsigned level = atomic_exchange(&bar_limit, 0);
    return level && zb_network_joined() ? level : 0;
}

// Called only for a validated Level Control adjustment on endpoint 2. A
// repeated absolute limit may produce no ZCL attribute change at all.
static void observe_bar_level(const esp_zb_apsde_data_ind_t *ind, int64_t now)
{
    const uint8_t *f = ind->asdu;
    if (ind->src_short_addr != 0 || (f[0] & 0xe0)) return;
    if ((f[2] != 0 && f[2] != 4) || (f[3] != 254 && (f[3] < 1 || f[3] > 3))) {
        atomic_store(&bar_limit, 0);
        return;
    }
    if (ind->asdu_length != 6 && ind->asdu_length != 8) return;

    // Remember the first move too: once its callback updates bar_target, a
    // retransmission of that frame must not look like a new user request.
    typedef struct { int64_t until; uint8_t seq, cmd, level; } limit_frame_t;
    static limit_frame_t recent[4];
    static unsigned cursor;
    for (unsigned i = 0; i < 4; ++i)
        if (now < recent[i].until && recent[i].seq == f[1] &&
            recent[i].cmd == f[2] && recent[i].level == f[3]) return;
    recent[cursor++ % 4] = (limit_frame_t){now + 1000000, f[1], f[2], f[3]};
    atomic_store(&bar_limit, bar_target.on && bar_target.level == f[3] ? f[3] : 0);
}

// The physical remote can change the lamp without changing its Zigbee shadow.
// Give the stack first chance to report an attribute write. For an unchanged
// value it may report nothing, in which case forward just ON or OFF once.
static void repeat_power(uint8_t unused)
{
    if (!power_waiting) return;
    power_waiting = false;
    if (!zb_network_joined() || intent != BRIDGE_POWER) return;
    power_echo_until = esp_timer_get_time() + 1000000;
    bridge_update_t update = {.state = target, .intent = BRIDGE_POWER};
    xQueueOverwrite(requested, &update);
    ESP_LOGI(TAG, "ZB repeat power=%s (no attribute callback)", target.on ? "on" : "off");
}

static void cancel_power_repeat(void)
{
    if (power_waiting) esp_zb_scheduler_alarm_cancel(repeat_power, 0);
    power_waiting = false;
    power_echo_until = 0;
}

static bool apply_evening(void)
{
    if (!evening_goal || !target.on || target.level != evening_goal ||
        esp_timer_get_time() >= evening_until) return false;
    evening_goal = 0;
    target.mireds = LIGHT_EVENING_MIREDS;
    local_write = LAMP_ENDPOINT;
    if (esp_zb_zcl_set_attribute_val(LAMP_ENDPOINT, COLOR, SERVER, A_TEMP, &target.mireds, false)
        != ESP_ZB_ZCL_STATUS_SUCCESS) ESP_LOGW(TAG, "ZB evening temperature sync failed");
    local_write = 0;
    intent = BRIDGE_EVENING;
    intent_until = esp_timer_get_time() + 200000;
    ESP_LOGI(TAG, "ZB explicit 30%% -> evening");
    return true;
}

static void repeat_evening(uint8_t unused)
{
    if (!zb_network_joined()) return;
    if (apply_evening()) {
        // A repeated request at the same brightness may have no attribute callback.
        bridge_update_t update = {.state = target, .intent = BRIDGE_EVENING};
        xQueueOverwrite(requested, &update);
    }
}

// ON can generate a second attribute callback restoring a previous level.
// Record intent, while leaving command handling to the Zigbee stack.
static bool observe_command(esp_zb_apsde_data_ind_t ind)
{
    if (!ind.status && ind.src_short_addr == 0 && ind.profile_id == ESP_ZB_AF_HA_PROFILE_ID)
        zb_network_rx(ind.lqi);
    if (ind.status || ind.profile_id != ESP_ZB_AF_HA_PROFILE_ID || !zb_network_joined())
        return false;
    if (ind.dst_endpoint == BAR_ENDPOINT && bar_requested) {
        // A hub may read attributes or configure reporting long before the
        // first user command. Distinguish this from merely joining the PAN.
        if (ind.src_short_addr == 0 && ind.asdu && ind.asdu_length >= 3 &&
            (ind.asdu[0] & 0x0e) == 0 && !atomic_exchange(&bar_seen, true))
            ESP_LOGI(TAG, "ZB hub contacted ep=%u cluster=%04x cmd=%02x",
                     BAR_ENDPOINT, ind.cluster_id, ind.asdu[2]);
        // The bar only has a toggle. Never replay a same-state power command
        // or interpret a particular brightness as the chandelier night mode.
        bridge_intent_t kind = bridge_zcl_intent(ind.cluster_id, ind.asdu, ind.asdu_length);
        if (kind == BRIDGE_UNKNOWN) return false;
        const int64_t now = esp_timer_get_time();
        if (kind == BRIDGE_POWER) {
            if (ind.asdu[2] != 1) atomic_store(&bar_limit, 0);
            // A standalone OFF/ON can cause a temporary level 1 or a fade
            // back to the stored level. The bar remembers its own brightness.
            // Preserve a Level command followed immediately by a trailing ON.
            if (ind.asdu[2] != 1 || now >= bar_level_until) {
                bar_power_until = now + 500000;
                bar_level_until = 0;
            }
        } else if (ind.cluster_id == LEVEL) {
            observe_bar_level(&ind, now);
            bar_power_until = 0;
            bar_level_until = now + 200000;
        }
        ESP_LOGI(TAG, "ZB bar request ep=%u cluster=%04x cmd=%02x src=%04x",
                 BAR_ENDPOINT, ind.cluster_id, ind.asdu[2], ind.src_short_addr);
        return false;
    }
    if (ind.dst_endpoint != LAMP_ENDPOINT) return false;
    bridge_intent_t kind = bridge_zcl_intent(ind.cluster_id, ind.asdu, ind.asdu_length);
    if (kind == BRIDGE_UNKNOWN) return false;
    cancel_power_repeat();
    int64_t now = esp_timer_get_time();
    // Inspect the requested endpoint of a fade, never an intermediate level.
    // An explicit temperature or a new level supersedes the shortcut.
    if (ind.cluster_id != ONOFF || ind.asdu[2] != 1 || now >= intent_until) {
        evening_goal = bridge_evening_target(ind.cluster_id, ind.asdu, ind.asdu_length);
        if (evening_goal) {
            evening_until = now + 5000000;
            esp_zb_scheduler_alarm_cancel(repeat_evening, 0);
            esp_zb_scheduler_alarm(repeat_evening, 0, 150);
        }
    }
    if (kind == BRIDGE_ADJUST || now >= intent_until ||
        (intent != BRIDGE_ADJUST && intent != BRIDGE_EVENING) ||
        ind.asdu[2] == 0) intent = kind;
    intent_until = now + 200000;
    if (ind.cluster_id == ONOFF && ind.asdu[2] <= 1 && ind.src_short_addr == 0) {
        power_seen = true;
        // Only a standalone, same-state request from the coordinator can
        // repeat. A trailing ON must not replace a brightness or night command.
        if (intent == BRIDGE_POWER && target.on == (ind.asdu[2] == 1)) {
            esp_zb_scheduler_alarm_cancel(repeat_evening, 0);
            power_waiting = true;
            esp_zb_scheduler_alarm(repeat_power, 0, 100);
        }
    }
    ESP_LOGI(TAG, "ZB request cluster=%04x cmd=%02x src=%04x",
             ind.cluster_id, ind.asdu[2], ind.src_short_addr);
    return false;
}

static esp_err_t action(esp_zb_core_action_callback_id_t id, const void *payload)
{
    if (id != ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID || !zb_network_joined()) return ESP_OK;
    const esp_zb_zcl_set_attr_value_message_t *msg = payload;
    if (!msg || msg->info.status != ESP_ZB_ZCL_STATUS_SUCCESS ||
        msg->info.dst_endpoint == local_write || !msg->attribute.data.value) return ESP_OK;
    const bool bar = msg->info.dst_endpoint == BAR_ENDPOINT && bar_requested;
    if (!bar && msg->info.dst_endpoint != LAMP_ENDPOINT) return ESP_OK;
    light_state_t *dest = bar ? &bar_target : &target;
    const uint16_t cluster = msg->info.cluster, attr = msg->attribute.id;
    const esp_zb_zcl_attribute_data_t data = msg->attribute.data;
    const uint8_t first = data.size ? *(const uint8_t *)data.value : 0;
    if (cluster == ONOFF && attr == A_POWER && data.type == ESP_ZB_ZCL_ATTR_TYPE_BOOL &&
        data.size == 1 && first <= 1) {
        // Ignore an echo after fallback. A new explicit request, even an
        // identical one, clears the guard before its callback runs.
        if (!bar && target.on == (first != 0) && esp_timer_get_time() < power_echo_until)
            return ESP_OK;
        dest->on = first != 0;
    } else if (cluster == LEVEL && attr == A_LEVEL && data.type == ESP_ZB_ZCL_ATTR_TYPE_U8 &&
               data.size == 1 && first < 255) {
        if (bar && esp_timer_get_time() < bar_power_until) return ESP_OK;
        if (first == 0) dest->on = false;
        else dest->level = first;
    } else if (cluster == COLOR && attr == A_TEMP && data.type == ESP_ZB_ZCL_ATTR_TYPE_U16 &&
               data.size == sizeof(uint16_t)) {
        uint16_t temp;
        memcpy(&temp, data.value, sizeof(temp));
        if (temp == 0 || temp == UINT16_MAX) return ESP_OK;
        dest->mireds = temp < LIGHT_MIN_MIREDS ? LIGHT_MIN_MIREDS :
                       temp > LIGHT_MAX_MIREDS ? LIGHT_MAX_MIREDS : temp;
    } else {
        return ESP_OK;
    }
    if (bar) {
        if (!bar_target.on || bar_target.level != atomic_load(&bar_limit))
            atomic_store(&bar_limit, 0);
        bridge_update_t update = {.state = bar_target};
        xQueueOverwrite(bar_requested, &update);
        return ESP_OK;
    }
    cancel_power_repeat();
    if (cluster == COLOR) evening_goal = 0;
    if (cluster == LEVEL || cluster == ONOFF) apply_evening();
    // A level transition may emit a long series of updates. Only keep the newest.
    bridge_update_t update = {
        .state = target,
        .intent = esp_timer_get_time() < intent_until ? intent : BRIDGE_UNKNOWN,
    };
    xQueueOverwrite(requested, &update);
    return ESP_OK;
}

bool bridge_next(bridge_update_t *out)
{
    return xQueueReceive(requested, out, 0) == pdTRUE;
}

bool bridge_bar_next(light_state_t *out)
{
    bridge_update_t update;
    if (!bar_requested || xQueueReceive(bar_requested, &update, 0) != pdTRUE) return false;
    *out = update.state;
    return true;
}

// Called only under the Zigbee lock. Echo suppression is scoped to the endpoint.
static bool sync_attributes(uint8_t ep, light_state_t state)
{
    local_write = ep;
    bool ok = esp_zb_zcl_set_attribute_val(ep, ONOFF, SERVER, A_POWER, &state.on, false) == ESP_ZB_ZCL_STATUS_SUCCESS;
    ok &= esp_zb_zcl_set_attribute_val(ep, LEVEL, SERVER, A_LEVEL, &state.level, false) == ESP_ZB_ZCL_STATUS_SUCCESS;
    ok &= esp_zb_zcl_set_attribute_val(ep, COLOR, SERVER, A_TEMP, &state.mireds, false) == ESP_ZB_ZCL_STATUS_SUCCESS;
    local_write = 0;
    return ok;
}

bool bridge_set_local(light_state_t state)
{
    if (!zb_network_started() || !esp_zb_lock_acquire(pdMS_TO_TICKS(200)))
        return false;
    xQueueReset(requested);
    cancel_power_repeat();
    evening_goal = 0;
    intent_until = 0;
    target = state;
    bool ok = sync_attributes(LAMP_ENDPOINT, state);
    esp_zb_lock_release();
    return ok;
}

static void stack_task(void *arg)
{
    esp_zb_cfg_t config = {
        .esp_zb_role = ESP_ZB_DEVICE_TYPE_ED,
        .install_code_policy = false,
        .nwk_cfg.zed_cfg = { .ed_timeout = ESP_ZB_ED_AGING_TIMEOUT_64MIN, .keep_alive = 3000 }
    };
    esp_zb_init(&config);
    esp_zb_set_rx_on_when_idle(true);
    esp_zb_ep_list_t *endpoint = lamp_endpoint_create(target, bar_requested ? &bar_target : NULL);
    if (!endpoint || esp_zb_device_register(endpoint) != ESP_OK) goto failed;
    ESP_LOGI(TAG, "ZB registered endpoints=%s", bar_requested ? "1,2" : "1");
    esp_zb_core_action_handler_register(action);
    esp_zb_aps_data_indication_handler_register(observe_command);
    if (esp_zb_set_primary_network_channel_set(ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK) != ESP_OK ||
        esp_zb_start(false) != ESP_OK) goto failed;
    esp_zb_stack_main_loop();
failed:
    zb_network_failed();
    ESP_LOGE(TAG, "Zigbee startup failed");
    vTaskDelete(NULL);
}

bool bridge_bar_set_local(light_state_t state)
{
    if (!bar_requested || !zb_network_started() || !esp_zb_lock_acquire(pdMS_TO_TICKS(200)))
        return false;
    // The Zigbee task can enqueue another command while the main task sends
    // a radio packet. Preserve that command and its attributes for the next poll.
    bool ok = false;
    if (uxQueueMessagesWaiting(bar_requested) == 0) {
        if (!state.on || state.level != atomic_load(&bar_limit)) atomic_store(&bar_limit, 0);
        bar_target = state;
        ok = sync_attributes(BAR_ENDPOINT, state);
    }
    esp_zb_lock_release();
    return ok;
}

void bridge_start(light_state_t initial, const light_state_t *bar_initial)
{
    target = initial;
    requested = xQueueCreate(1, sizeof(bridge_update_t));
    if (!requested) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    if (bar_initial) {
        bar_target = *bar_initial;
        bar_requested = xQueueCreate(1, sizeof(bridge_update_t));
        if (!bar_requested) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }
    esp_zb_platform_config_t platform = {
        .radio_config.radio_mode = ZB_RADIO_MODE_NATIVE,
        .host_config.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE,
    };
    ESP_ERROR_CHECK(esp_zb_platform_config(&platform));
    if (xTaskCreate(stack_task, "zigbee", 8192, NULL, 5, NULL) != pdPASS)
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
}
