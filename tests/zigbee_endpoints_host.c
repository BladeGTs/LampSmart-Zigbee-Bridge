// Simulate the ESP Zigbee SDK and FreeRTOS for the actual two-endpoint bridge.
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef int esp_err_t;
#include "zigbee.h"
#include "zb_network.h"

enum {
    ESP_OK, ESP_ERR_NO_MEM, pdTRUE = 1, pdPASS = 1,
    ESP_ZB_ZCL_STATUS_SUCCESS = 0, ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID = 1,
    ESP_ZB_AF_HA_PROFILE_ID = 0x0104, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE = 1,
    ESP_ZB_ZCL_CLUSTER_ID_BASIC = 0, ESP_ZB_ZCL_CLUSTER_ID_ON_OFF = 6,
    ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL = 8, ESP_ZB_ZCL_CLUSTER_ID_COLOR_CONTROL = 0x300,
    ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID = 0, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID = 0,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_ID = 7,
    ESP_ZB_ZCL_ATTR_TYPE_BOOL = 0x10, ESP_ZB_ZCL_ATTR_TYPE_U8 = 0x20, ESP_ZB_ZCL_ATTR_TYPE_U16 = 0x21,
    ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID,
    ESP_ZB_ZCL_BASIC_POWER_SOURCE_MAINS_SINGLE_PHASE,
    ESP_ZB_ZCL_COLOR_CONTROL_OPTIONS_DEFAULT_VALUE, ESP_ZB_ZCL_LEVEL_CONTROL_OPTIONS_DEFAULT_VALUE,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_REMAINING_TIME_ID, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_OPTIONS_ID, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_ENHANCED_COLOR_MODE_ID,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_CAPABILITIES_ID,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MIN_MIREDS_ID,
    ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MAX_MIREDS_ID,
    ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_REMAINING_TIME_ID, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_MIN_LEVEL_ID,
    ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_MAX_LEVEL_ID, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_OPTIONS_ID,
    ESP_ZB_DEVICE_TYPE_ED, ESP_ZB_ED_AGING_TIMEOUT_64MIN, ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK,
    ZB_RADIO_MODE_NATIVE, ZB_HOST_CONNECTION_MODE_NONE,
};
#define ESP_ERROR_CHECK(e) assert((e) == ESP_OK)
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))
#define pdMS_TO_TICKS(ms) (ms)

typedef struct { light_state_t state; char *model; } esp_zb_cluster_list_t;
typedef esp_zb_cluster_list_t esp_zb_attribute_list_t;
typedef struct { esp_zb_cluster_list_t *store[3]; } esp_zb_ep_list_t;
typedef struct { int endpoint, app_profile_id, app_device_id, app_device_version; } esp_zb_endpoint_config_t;
typedef struct { struct { int power_source; } basic_cfg; struct { bool on_off; } on_off_cfg; } esp_zb_on_off_light_cfg_t;
typedef struct { uint8_t current_level; } esp_zb_level_cluster_cfg_t;
#define ESP_ZB_DEFAULT_ON_OFF_LIGHT_CONFIG() {0}
static esp_zb_ep_list_t endpoints;
static esp_zb_cluster_list_t clusters[2], *building;
static unsigned count;
static esp_zb_ep_list_t *esp_zb_ep_list_create(void) { return &endpoints; }
static esp_zb_cluster_list_t *esp_zb_on_off_light_clusters_create(esp_zb_on_off_light_cfg_t *cfg)
{
    assert(count < 2);
    building = &clusters[count++];
    building->state.on = cfg->on_off_cfg.on_off;
    return building;
}
#define esp_zb_cluster_list_get_cluster(c, id, role) (c)
static int esp_zb_basic_cluster_add_attr(esp_zb_attribute_list_t *c, int id, char *s)
{
    assert((size_t)*s == strlen(s + 1));
    if (id == ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID) c->model = s + 1;
    return ESP_OK;
}
static esp_zb_attribute_list_t *esp_zb_level_cluster_create(esp_zb_level_cluster_cfg_t *cfg)
{
    building->state.level = cfg->current_level;
    return building;
}
#define esp_zb_zcl_attr_list_create(id) building
static int add_attr(esp_zb_attribute_list_t *c, int id, void *val)
{
    if (id == ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_ID) c->state.mireds = *(uint16_t *)val;
    return ESP_OK;
}
#define esp_zb_color_control_cluster_add_attr add_attr
#define esp_zb_level_cluster_add_attr add_attr
#define esp_zb_cluster_list_add_level_cluster(c, l, r) (assert((c) == (l)), ESP_OK)
#define esp_zb_cluster_list_add_color_control_cluster(c, l, r) (assert((c) == (l)), ESP_OK)
static int esp_zb_ep_list_add_ep(esp_zb_ep_list_t *ep, esp_zb_cluster_list_t *c, esp_zb_endpoint_config_t cfg)
{
    assert(cfg.app_profile_id == 0x0104 && cfg.app_device_id == 0x010c);
    assert(cfg.endpoint >= 1 && cfg.endpoint <= 2 && !ep->store[cfg.endpoint]);
    ep->store[cfg.endpoint] = c;
    return ESP_OK;
}

typedef int esp_zb_core_action_callback_id_t;
typedef struct {
    uint8_t status, dst_endpoint;
    uint16_t profile_id, cluster_id, src_short_addr;
    int lqi;
    uint8_t *asdu;
    size_t asdu_length;
} esp_zb_apsde_data_ind_t;
typedef struct { uint8_t type; uint16_t size; void *value; } esp_zb_zcl_attribute_data_t;
typedef struct {
    struct { uint8_t status, dst_endpoint; uint16_t cluster; } info;
    struct { uint16_t id; esp_zb_zcl_attribute_data_t data; } attribute;
} esp_zb_zcl_set_attr_value_message_t;
typedef struct {
    int esp_zb_role, install_code_policy;
    struct { struct { int ed_timeout, keep_alive; } zed_cfg; } nwk_cfg;
} esp_zb_cfg_t;
typedef struct { struct { int radio_mode; } radio_config; struct { int host_connection_mode; } host_config; } esp_zb_platform_config_t;
#define esp_zb_init(cfg) ((void)(cfg))
#define esp_zb_set_rx_on_when_idle(v) ((void)0)
#define esp_zb_device_register(ep) (assert((ep) == &endpoints), ESP_OK)
#define esp_zb_core_action_handler_register(cb) ((void)(cb))
#define esp_zb_aps_data_indication_handler_register(cb) ((void)(cb))
#define esp_zb_set_primary_network_channel_set(ch) ESP_OK
#define esp_zb_start(flag) ESP_OK
#define esp_zb_stack_main_loop() return
#define esp_zb_platform_config(cfg) ((void)(cfg), ESP_OK)
#define xTaskCreate(fn, name, size, arg, prio, handle) (fn(arg), pdPASS)
#define vTaskDelete(task) assert(false)
static bool joined = true, locked;
bool zb_network_joined(void) { return joined; }
bool zb_network_started(void) { return true; }
void zb_network_failed(void) { assert(false); }
void zb_network_rx(int lqi) {}
static int64_t now = 1000000;
static int64_t esp_timer_get_time(void) { return now; }
static bool esp_zb_lock_acquire(int timeout) { assert(!locked); return locked = true; }
static void esp_zb_lock_release(void) { assert(locked); locked = false; }
static void (*alarm_fn)(uint8_t);
static void esp_zb_scheduler_alarm(void (*fn)(uint8_t), uint8_t arg, unsigned delay)
{
    assert(!alarm_fn);
    alarm_fn = fn;
}
static void esp_zb_scheduler_alarm_cancel(void (*fn)(uint8_t), uint8_t arg)
{
    if (fn == alarm_fn) alarm_fn = NULL;
}
static void fire(void)
{
    void (*fn)(uint8_t) = alarm_fn;
    assert(fn);
    alarm_fn = NULL;
    now += 150000;
    fn(0);
}
typedef struct { bool pending; bridge_update_t item; } queue_t, *QueueHandle_t;
static queue_t queues[2];
static int n_queues;
static QueueHandle_t xQueueCreate(int capacity, size_t item_size)
{
    assert(n_queues < 2 && capacity == 1 && item_size == sizeof(bridge_update_t));
    return &queues[n_queues++];
}
static void xQueueOverwrite(QueueHandle_t q, const bridge_update_t *item) { q->item = *item; q->pending = true; }
static bool xQueueReceive(QueueHandle_t q, bridge_update_t *out, int wait)
{
    if (!q->pending) return false;
    *out = q->item;
    q->pending = false;
    return true;
}
static void xQueueReset(QueueHandle_t q) { q->pending = false; }
static int uxQueueMessagesWaiting(QueueHandle_t q) { assert(locked); return q->pending; }
static int esp_zb_zcl_set_attribute_val(uint8_t ep, uint16_t cluster, uint8_t role, uint16_t attr, void *val, bool check);

#include "zb_endpoint.c"
#include "zigbee.c"

static void change(uint8_t ep, uint16_t cluster, uint16_t value)
{
    uint8_t type = cluster == ONOFF ? ESP_ZB_ZCL_ATTR_TYPE_BOOL :
                   cluster == LEVEL ? ESP_ZB_ZCL_ATTR_TYPE_U8 : ESP_ZB_ZCL_ATTR_TYPE_U16;
    uint8_t one = value;
    uint16_t id = cluster == COLOR ? A_TEMP : 0;
    esp_zb_zcl_set_attr_value_message_t msg = {
        {0, ep, cluster}, {id, {type, cluster == COLOR ? 2 : 1, cluster == COLOR ? (void *)&value : (void *)&one}}
    };
    assert(action(ESP_ZB_CORE_SET_ATTR_VALUE_CB_ID, &msg) == ESP_OK);
}
static int esp_zb_zcl_set_attribute_val(uint8_t ep, uint16_t cluster, uint8_t role, uint16_t attr, void *val, bool check)
{
    assert(ep == 1 || ep == 2);
    light_state_t *s = &endpoints.store[ep]->state;
    if (cluster == LEVEL) s->level = *(uint8_t *)val;
    else if (cluster == ONOFF) s->on = *(bool *)val;
    else s->mireds = *(uint16_t *)val;
    change(ep, cluster, cluster == COLOR ? *(uint16_t *)val : *(uint8_t *)val);
    return ESP_OK;
}
static void request(uint8_t ep, uint16_t src, uint16_t cluster, uint8_t *frame, unsigned len)
{
    esp_zb_apsde_data_ind_t ind = {.dst_endpoint = ep, .src_short_addr = src,
        .profile_id = ESP_ZB_AF_HA_PROFILE_ID, .cluster_id = cluster, .asdu = frame, .asdu_length = len};
    assert(!observe_command(ind));
}
static void equal(light_state_t a, light_state_t b)
{
    assert(a.on == b.on && a.level == b.level && a.mireds == b.mireds);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const bool single = !strcmp(argv[1], "single");
    light_state_t lamp = {true, 76, 329}, bar = {true, 120, 213}, s;
    bridge_update_t u;
    uint8_t on[] = {1, 21, 1}, off[] = {1, 22, 0}, level[] = {1, 23, 4, 76, 0, 0};
    bridge_start(lamp, single ? NULL : &bar);
    assert(!strcmp(endpoints.store[1]->model, "C6 Lamp Bridge"));
    equal(endpoints.store[1]->state, lamp);
    assert(!bridge_next(&u) && !bridge_bar_next(&s));
    if (single) {
        assert(count == 1 && !endpoints.store[2] && n_queues == 1);
        request(2, 0, ONOFF, on, sizeof(on));
        change(2, LEVEL, 30);
        assert(!bridge_bar_set_local(bar) && !bridge_bar_seen() && !bridge_next(&u) && !bridge_bar_next(&s));
        assert(!bridge_bar_take_limit());
        return 0;
    }
    assert(count == 2 && n_queues == 2 && endpoints.store[1] != endpoints.store[2]);
    assert(!strcmp(endpoints.store[2]->model, "C6 Monitor Bar"));
    equal(endpoints.store[2]->state, bar);
    if (!strcmp(argv[1], "queues")) {
        change(1, LEVEL, 101);
        change(2, LEVEL, 100);
        change(2, LEVEL, 97);
        change(2, COLOR, 313);
        change(3, ONOFF, 0);
        assert(!bridge_bar_set_local(bar));
        assert(bridge_bar_next(&s) && !bridge_bar_next(&s));
        equal(s, (light_state_t){true, 97, 313});
        assert(bridge_bar_set_local(bar));
        equal(endpoints.store[2]->state, bar);
        assert(!bridge_bar_next(&s) && bridge_next(&u));
        equal(u.state, (light_state_t){true, 101, 329});
        change(2, ONOFF, 0);
        assert(bridge_set_local(lamp) && !bridge_next(&u));
        assert(bridge_bar_next(&s));
        equal(s, (light_state_t){false, bar.level, bar.mireds});
        change(2, ONOFF, 2);
        change(2, LEVEL, 255);
        change(2, COLOR, 0);
        joined = false;
        change(2, ONOFF, 1);
        assert(!bridge_bar_next(&s));
    } else if (!strcmp(argv[1], "shortcuts")) {
        request(1, 0, LEVEL, level, sizeof(level));
        request(2, 0, LEVEL, level, sizeof(level));
        change(2, LEVEL, 76);
        assert(bridge_bar_next(&s) && !bridge_next(&u));
        equal(s, (light_state_t){true, 76, bar.mireds});
        fire();
        assert(bridge_next(&u) && u.intent == BRIDGE_EVENING);
        now += 500000;
        request(1, 0, ONOFF, on, sizeof(on));
        assert(bridge_take_power_request());
        request(2, 0, ONOFF, on, sizeof(on));
        assert(!bridge_take_power_request() && !bridge_bar_next(&s));
        change(2, COLOR, 271);
        assert(bridge_bar_next(&s) && s.mireds == 271);
        fire();
        assert(bridge_next(&u) && u.intent == BRIDGE_POWER);
    } else if (!strcmp(argv[1], "hub")) {
        uint8_t read[] = {0, 0, 0, 0, 0};
        request(1, 0, ONOFF, read, sizeof(read));
        request(2, 1, ONOFF, read, sizeof(read));
        request(2, 0, ONOFF, NULL, 0);
        assert(!bridge_bar_seen());
        request(2, 0, ONOFF, read, sizeof(read));
        assert(bridge_bar_seen() && !bridge_bar_next(&s) && !bridge_next(&u));
    } else if (!strcmp(argv[1], "power")) {
        request(2, 0, ONOFF, off, sizeof(off));
        change(2, LEVEL, 1);
        change(2, ONOFF, 0);
        assert(bridge_bar_next(&s));
        equal(s, (light_state_t){false, bar.level, bar.mireds});
        request(2, 0, ONOFF, on, sizeof(on));
        change(2, ONOFF, 1);
        change(2, LEVEL, 1);
        assert(bridge_bar_next(&s));
        equal(s, bar);
        request(2, 0, LEVEL, level, sizeof(level));
        request(2, 0, ONOFF, on, sizeof(on));
        change(2, LEVEL, 76);
        assert(bridge_bar_next(&s));
        equal(s, (light_state_t){true, 76, bar.mireds});
        assert(!alarm_fn && !bridge_next(&u));
    } else if (!strcmp(argv[1], "limit")) {
        bar.level = 76; // 30% has its normal meaning on EP2.
        assert(bridge_bar_set_local(bar));
        level[3] = 254;
        request(2, 0, LEVEL, level, sizeof(level));
        change(2, LEVEL, 190);
        change(2, LEVEL, 254);
        assert(bridge_bar_next(&s) && !bridge_bar_take_limit());
        equal(s, (light_state_t){true, 254, bar.mireds});
        // A retransmission of the initial move is not a user repeat.
        request(2, 0, LEVEL, level, sizeof(level));
        assert(!bridge_bar_take_limit());
        ++level[1];
        request(2, 0, LEVEL, level, sizeof(level));
        request(2, 0, LEVEL, level, sizeof(level));
        assert(bridge_bar_take_limit() == 254 && !bridge_bar_take_limit());
        assert(!bridge_bar_next(&s) && !bridge_next(&u) && !alarm_fn);
        request(2, 0, LEVEL, level, sizeof(level));
        assert(!bridge_bar_take_limit());
        now += 1100000; // Reuse of the same sequence after the duplicate window.
        request(2, 0, LEVEL, level, sizeof(level));
        change(2, LEVEL, 254);
        assert(bridge_bar_take_limit() == 254 && !bridge_bar_take_limit());
        assert(bridge_bar_next(&s));
        equal(s, (light_state_t){true, 254, bar.mireds});
    } else if (!strcmp(argv[1], "scope")) {
        uint8_t frame[] = {0x11, 0, 0, 254, 0, 0, 0, 0};
        bar.level = 254;
        assert(bridge_bar_set_local(bar));
        request(1, 0, LEVEL, frame, 6);
        request(2, 1, LEVEL, frame, 6);
        request(2, 0, LEVEL, frame, 5);
        request(2, 0, LEVEL, frame, 7);
        frame[0] = 0x21;
        request(2, 0, LEVEL, frame, 6);
        frame[0] = 1;
        frame[2] = 1;
        request(2, 0, LEVEL, frame, 6);
        assert(!bridge_bar_take_limit());
        frame[2] = 0;
        for (int i = 1; i <= 4; ++i) {
            frame[1]++;
            bar.level = frame[3] = i;
            assert(bridge_bar_set_local(bar));
            request(2, 0, LEVEL, frame, sizeof(frame));
            assert(bridge_bar_take_limit() == (i <= 3 ? i : 0));
        }
        assert(!bridge_bar_next(&s) && !bridge_next(&u));
    } else if (!strcmp(argv[1], "cancel")) {
        bar.level = level[3] = 254;
        assert(bridge_bar_set_local(bar));
        request(2, 0, LEVEL, level, sizeof(level));
        request(2, 0, ONOFF, off, sizeof(off));
        assert(!bridge_bar_take_limit());
        change(2, ONOFF, 0);
        assert(bridge_bar_next(&s) && !s.on);
        level[1]++;
        request(2, 0, LEVEL, level, sizeof(level));
        assert(!bridge_bar_take_limit()); // Never wake the lamp for a repeated limit.
        assert(bridge_bar_set_local(bar));
        level[1]++;
        request(2, 0, LEVEL, level, sizeof(level));
        uint8_t mid[] = {1, 40, 4, 76, 0, 0};
        request(2, 0, LEVEL, mid, sizeof(mid));
        assert(!bridge_bar_take_limit());
        level[1]++;
        request(2, 0, LEVEL, level, sizeof(level));
        change(2, LEVEL, 87);
        assert(!bridge_bar_take_limit() && bridge_bar_next(&s) && s.level == 87);
        assert(bridge_bar_set_local(bar));
        level[1]++;
        request(2, 0, LEVEL, level, sizeof(level));
        bar.level = 177;
        assert(bridge_bar_set_local(bar) && !bridge_bar_take_limit());
        assert(!bridge_bar_next(&s) && !bridge_next(&u) && !alarm_fn);
    } else assert(false);
    assert(!locked);
}
