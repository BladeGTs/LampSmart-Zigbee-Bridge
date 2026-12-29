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
static light_state_t target; // Accessed by the stack or with the Zigbee lock held.
static bool local_write;
static bridge_intent_t intent;
static int64_t intent_until;
static uint8_t evening_goal;
static int64_t evening_until;
static atomic_bool power_seen;
static bool power_waiting;
static int64_t power_echo_until;

bool bridge_take_power_request(void)
{
    return atomic_exchange(&power_seen, false);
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
    local_write = true;
    if (esp_zb_zcl_set_attribute_val(LAMP_ENDPOINT, COLOR, SERVER, A_TEMP, &target.mireds, false)
        != ESP_ZB_ZCL_STATUS_SUCCESS) ESP_LOGW(TAG, "ZB evening temperature sync failed");
    local_write = false;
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
    if (ind.status || ind.dst_endpoint != LAMP_ENDPOINT ||
        ind.profile_id != ESP_ZB_AF_HA_PROFILE_ID || !zb_network_joined()) return false;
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
    if (id != ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID || local_write || !zb_network_joined()) return ESP_OK;
    const esp_zb_zcl_set_attr_value_message_t *msg = payload;
    if (!msg || msg->info.status != ESP_ZB_ZCL_STATUS_SUCCESS ||
        msg->info.dst_endpoint != LAMP_ENDPOINT || !msg->attribute.data.value) return ESP_OK;
    const uint16_t cluster = msg->info.cluster, attr = msg->attribute.id;
    const esp_zb_zcl_attribute_data_t data = msg->attribute.data;
    const uint8_t first = data.size ? *(const uint8_t *)data.value : 0;
    if (cluster == ONOFF && attr == A_POWER && data.type == ESP_ZB_ZCL_ATTR_TYPE_BOOL &&
        data.size == 1 && first <= 1) {
        // Ignore an echo after fallback. A new explicit request, even an
        // identical one, clears the guard before its callback runs.
        if (target.on == (first != 0) && esp_timer_get_time() < power_echo_until)
            return ESP_OK;
        target.on = first != 0;
    } else if (cluster == LEVEL && attr == A_LEVEL && data.type == ESP_ZB_ZCL_ATTR_TYPE_U8 &&
               data.size == 1 && first < 255) {
        if (first == 0) target.on = false;
        else target.level = first;
    } else if (cluster == COLOR && attr == A_TEMP && data.type == ESP_ZB_ZCL_ATTR_TYPE_U16 &&
               data.size == sizeof(uint16_t)) {
        uint16_t temp;
        memcpy(&temp, data.value, sizeof(temp));
        if (temp == 0 || temp == UINT16_MAX) return ESP_OK;
        target.mireds = temp < LIGHT_MIN_MIREDS ? LIGHT_MIN_MIREDS :
                        temp > LIGHT_MAX_MIREDS ? LIGHT_MAX_MIREDS : temp;
    } else {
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

bool bridge_set_local(light_state_t state)
{
    if (!zb_network_started() || !esp_zb_lock_acquire(pdMS_TO_TICKS(200)))
        return false;
    local_write = true;
    xQueueReset(requested);
    cancel_power_repeat();
    evening_goal = 0;
    intent_until = 0;
    target = state;
    bool ok = esp_zb_zcl_set_attribute_val(LAMP_ENDPOINT, ONOFF, SERVER, A_POWER, &state.on, false) == ESP_ZB_ZCL_STATUS_SUCCESS;
    ok &= esp_zb_zcl_set_attribute_val(LAMP_ENDPOINT, LEVEL, SERVER, A_LEVEL, &state.level, false) == ESP_ZB_ZCL_STATUS_SUCCESS;
    ok &= esp_zb_zcl_set_attribute_val(LAMP_ENDPOINT, COLOR, SERVER, A_TEMP, &state.mireds, false) == ESP_ZB_ZCL_STATUS_SUCCESS;
    local_write = false;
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
    esp_zb_ep_list_t *endpoint = lamp_endpoint_create(target);
    if (!endpoint || esp_zb_device_register(endpoint) != ESP_OK) goto failed;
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

void bridge_start(light_state_t initial)
{
    target = initial;
    requested = xQueueCreate(1, sizeof(bridge_update_t));
    if (!requested) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    esp_zb_platform_config_t platform = {
        .radio_config.radio_mode = ZB_RADIO_MODE_NATIVE,
        .host_config.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE,
    };
    ESP_ERROR_CHECK(esp_zb_platform_config(&platform));
    if (xTaskCreate(stack_task, "zigbee", 8192, NULL, 5, NULL) != pdPASS)
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
}
