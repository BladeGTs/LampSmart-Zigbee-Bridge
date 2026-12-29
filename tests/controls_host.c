// Host simulation of the physical button and BLE session. No ESP-IDF or radio.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __NOINIT_ATTR
#define pdMS_TO_TICKS(ms) (ms)
enum {
    ESP_OK, GPIO_NUM_9 = 9, GPIO_MODE_INPUT, GPIO_PULLUP_ENABLE, ESP_RST_SW,
    ADV_TYPE_NONCONN_IND, BLE_ADDR_TYPE_PUBLIC, ADV_CHNL_ALL,
    ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY, BLE_SCAN_TYPE_PASSIVE,
    BLE_SCAN_FILTER_ALLOW_ALL, BLE_SCAN_DUPLICATE_DISABLE, ESP_GAP_SEARCH_INQ_RES_EVT,
    ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT, ESP_GAP_BLE_SCAN_START_COMPLETE_EVT,
    ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT, ESP_GAP_BLE_ADV_START_COMPLETE_EVT,
    ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT, ESP_GAP_BLE_SCAN_RESULT_EVT,
    ESP_BT_STATUS_SUCCESS = 0, pdTRUE = 1, pdFALSE = 0,
};
typedef int esp_err_t, esp_bt_status_t, esp_gap_ble_cb_event_t;
typedef struct { int pin_bit_mask, mode, pull_up_en; } gpio_config_t;
typedef struct { int adv_int_min, adv_int_max, adv_type, own_addr_type, channel_map,
                     adv_filter_policy; } esp_ble_adv_params_t;
typedef struct { int scan_type, own_addr_type, scan_filter_policy, scan_duplicate,
                     scan_interval, scan_window; } esp_ble_scan_params_t;
typedef struct {
    struct { int status; } scan_param_cmpl, scan_start_cmpl, adv_data_raw_cmpl,
                           adv_start_cmpl, adv_stop_cmpl;
    struct { int search_evt; uint8_t ble_adv[31], adv_data_len; } scan_rst;
} esp_ble_gap_cb_param_t;
typedef unsigned EventBits_t;
typedef EventBits_t *EventGroupHandle_t;

static int now, resets, joins, scans, frames, starts, stops, first, last, led;
static int press, duration, stop_at;
static bool down, standby;
static const char *network, *fault;
static EventBits_t bits;
static void (*callback)(int, esp_ble_gap_cb_param_t *);
static bool is(const char *name) { return !strcmp(fault, name); }
static int64_t esp_timer_get_time(void) { return (int64_t)now * 1000; }
static void vTaskDelay(int ms) { now += ms; assert(now <= 100000); }
static int esp_reset_reason(void) { return is("power") ? 0 : ESP_RST_SW; }
static void esp_restart(void) { ++resets; }
static uint32_t esp_random(void) { return 0xc340; }
static int gpio_config(const gpio_config_t *cfg) { assert(cfg->pin_bit_mask == 512); return ESP_OK; }
static int gpio_get_level(int pin)
{
    assert(pin == GPIO_NUM_9);
    if (!standby) return !down;
    return !((now >= press && now < press + duration) ||
             (stop_at >= 0 && now >= stop_at && now < stop_at + 200));
}
bool board_led_init(void) { return !is("led"); }
bool board_led_set(uint8_t r, uint8_t g, uint8_t b)
{
    led = (r << 16) | (g << 8) | b;
    return true;
}
const char *bridge_network(void) { return network; }
int bridge_join(void) { ++joins; network = "searching"; return ESP_OK; }
void remote_listen(void) { assert(false); }

static EventGroupHandle_t xEventGroupCreate(void) { return &bits; }
static void xEventGroupSetBits(EventGroupHandle_t e, unsigned mask) { *e |= mask; }
static unsigned xEventGroupGetBits(EventGroupHandle_t e) { return *e; }
static unsigned xEventGroupWaitBits(EventGroupHandle_t e, unsigned mask, int clear,
                                    int all, int ms)
{
    assert(!all);
    unsigned seen = *e;
    if (!(seen & mask)) vTaskDelay(ms);
    if (clear) *e &= ~mask;
    return seen;
}
static int esp_ble_gap_register_callback(void (*cb)(int, esp_ble_gap_cb_param_t *))
{
    callback = cb;
    return is("setup") ? -1 : ESP_OK;
}
static int complete(int event)
{
    esp_ble_gap_cb_param_t p = {0};
    callback(event, &p);
    return ESP_OK;
}
static int esp_ble_gap_set_scan_params(esp_ble_scan_params_t *p)
{
    assert(p->scan_type == BLE_SCAN_TYPE_PASSIVE);
    return complete(ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT);
}
static int esp_ble_gap_start_scanning(int seconds)
{
    assert(seconds == 6);
    ++scans;
    return complete(ESP_GAP_BLE_SCAN_START_COMPLETE_EVT);
}
static int esp_ble_gap_stop_scanning(void) { return ESP_OK; }
static int esp_ble_gap_config_adv_data_raw(uint8_t *frame, size_t len)
{
    assert(standby);
    assert(scans ? (len == (frames % 2 ? 30 : 31) && frame[4] == 0xff)
                 : (len == 31 && frame[4] == 3 && frame[5] == 0x77 && frame[6] == 0xf8));
    ++frames;
    return complete(ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT);
}
static int esp_ble_gap_start_advertising(esp_ble_adv_params_t *p)
{
    assert(p->adv_int_min == 0x20 && p->adv_int_max == 0x20);
    assert(p->adv_type == ADV_TYPE_NONCONN_IND && p->channel_map == ADV_CHNL_ALL);
    if (!starts++) first = now;
    if (is("lost-start")) return ESP_OK;
    if (scans && starts == 2 && is("generic-ack")) {
        esp_ble_gap_cb_param_t ack = {.scan_rst = {
            .search_evt = ESP_GAP_SEARCH_INQ_RES_EVT, .adv_data_len = 8,
            .ble_adv = {7, 0xff, 0xf1, 0, 0x47, 0xff, 0xfe, 2},
        }};
        callback(ESP_GAP_BLE_SCAN_RESULT_EVT, &ack);
    }
    return complete(ESP_GAP_BLE_ADV_START_COMPLETE_EVT);
}
static int esp_ble_gap_stop_advertising(void)
{
    ++stops;
    last = now;
    if (is("lost-stop")) return ESP_OK;
    return complete(ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT);
}

#include "controls.c"
#include "remote_session.c"

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--timeline")) {
        assert((argc - 2) % 4 == 0);
        fault = "none";
        assert(controls_init());
        for (int i = 2; i < argc; i += 4) {
            now = atoi(argv[i]);
            network = argv[i+1];
            down = atoi(argv[i+2]) != 0;
            if (atoi(argv[i+3])) controls_command();
            controls_poll(true);
            printf("LED %06x\n", led);
        }
        assert(!resets && !joins && !scans && !frames && !starts);
        return 0;
    }
    assert(argc == 7);
    int hold = atoi(argv[1]);
    network = argv[2];
    press = atoi(argv[3]);
    duration = atoi(argv[4]);
    stop_at = atoi(argv[5]);
    fault = argv[6];
    bool ready = controls_init();
    for (now = 0; now <= 500 + hold + 100 && !resets; now += 20) {
        down = (is("held") || now >= 500) && now < 500 + hold;
        controls_poll(!is("busy"));
    }
    assert(!starts && !scans && !frames);
    int result = led;
    if (resets) {
        now = 0;
        standby = true;
        remote_check_boot(!is("profile"), 0xa1b2c3d4, ready && !is("unready"));
        // A second soft reset must never replay a consumed request.
        int previous = resets;
        remote_check_boot(true, 0xa1b2c3d4, true);
        assert(resets == previous);
    }
    printf("%d %d %d %d %d %d %d %d %d %d\n", resets, joins, scans, frames,
           starts, stops, first, last, now, result);
}
