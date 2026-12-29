#include "remote_session.h"
#include "remote_listen.h"
#include "remote_packet.h"
#include "controls.h"
#include "esp_attr.h"
#include "esp_gap_ble_api.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include <stdio.h>

// Do not run a BLE scan alongside the Zigbee end device. A software restart
// temporarily selects a BLE-only boot. No persistent pairing or mode flag.
static __NOINIT_ATTR volatile uint32_t request;
#define REMOTE_REQUEST 0x726d7431U
#define LISTEN_REQUEST 0x72786f6eU
#define LAMP_REQUEST 0x6C616D70U

enum {
    SCAN_CONFIG = 1, SCAN_ON = 2, DATA_SET = 4, ADV_ON = 8, ADV_OFF = 16,
    FAILED = 32, GENERIC_ACK = 64, GROUP_ACK = 128, ACK = GENERIC_ACK | GROUP_ACK,
};
static EventGroupHandle_t events;
static uint32_t group;

void remote_prepare(session_t session)
{
    controls_show(KEY_NONE);
    puts(session == SESSION_LAMP ? "LAMP rebooting to standby, Zigbee paused" :
         session == SESSION_LISTEN ? "RX rebooting to passive scan, Zigbee paused" :
                       "REMOTE rebooting to standby, Zigbee paused");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(150));
    request = session == SESSION_LAMP ? LAMP_REQUEST :
              session == SESSION_LISTEN ? LISTEN_REQUEST : REMOTE_REQUEST;
    esp_restart();
}

static void result(EventBits_t bit, esp_bt_status_t status)
{
    xEventGroupSetBits(events, status == ESP_BT_STATUS_SUCCESS ? bit : FAILED);
}

static void gap_event(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p)
{
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT: result(SCAN_CONFIG, p->scan_param_cmpl.status); break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT: result(SCAN_ON, p->scan_start_cmpl.status); break;
    case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT: result(DATA_SET, p->adv_data_raw_cmpl.status); break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT: result(ADV_ON, p->adv_start_cmpl.status); break;
    case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT: result(ADV_OFF, p->adv_stop_cmpl.status); break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
            int kind = remote_ack(p->scan_rst.ble_adv, p->scan_rst.adv_data_len, group);
            if (kind) xEventGroupSetBits(events, kind == REMOTE_GROUP ? GROUP_ACK : GENERIC_ACK);
        }
        break;
    default: break;
    }
}

static bool completed(esp_err_t err, EventBits_t expected)
{
    if (err != ESP_OK) return false;
    EventBits_t bits = xEventGroupWaitBits(events, expected | FAILED, pdTRUE, pdFALSE,
                                           pdMS_TO_TICKS(400));
    return (bits & (expected | FAILED)) == expected;
}

static esp_ble_adv_params_t adv = {
    .adv_int_min = 0x20, .adv_int_max = 0x20, .adv_type = ADV_TYPE_NONCONN_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC, .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static bool exchange(void)
{
    esp_ble_scan_params_t scan = {
        .scan_type = BLE_SCAN_TYPE_PASSIVE, .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL, .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .scan_interval = 0x40, .scan_window = 0x40,
    };
    uint8_t fixed[31], addressed[30];
    uint32_t random = esp_random();
    remote_frames(group, random, random >> 8, fixed, addressed);
    if (!completed(esp_ble_gap_set_scan_params(&scan), SCAN_CONFIG) ||
        !completed(esp_ble_gap_start_scanning(6), SCAN_ON)) return false;

    // A single short attempt. Reuse the same counter and seed for every pair.
    int64_t deadline = esp_timer_get_time() + 5000000;
    for (unsigned i = 0; i < 20 && !(xEventGroupGetBits(events) & ACK); ++i) {
        if (esp_timer_get_time() >= deadline) return false;
        uint8_t *frame = i % 2 ? addressed : fixed;
        size_t length = i % 2 ? sizeof(addressed) : sizeof(fixed);
        if (!completed(esp_ble_gap_config_adv_data_raw(frame, length), DATA_SET)) return false;
        if (xEventGroupGetBits(events) & ACK) break;
        if (!completed(esp_ble_gap_start_advertising(&adv), ADV_ON)) return false;
        xEventGroupWaitBits(events, ACK, pdFALSE, pdFALSE, pdMS_TO_TICKS(200));
        if (!completed(esp_ble_gap_stop_advertising(), ADV_OFF)) return false;
    }
    esp_ble_gap_stop_scanning();
    EventBits_t bits = xEventGroupGetBits(events);
    puts(bits & GROUP_ACK ? "REMOTE response=group" :
         bits & GENERIC_ACK ? "REMOTE response=generic" : "REMOTE response=none");
    return true;
}

static bool button_confirmed(key_action_t mode)
{
    button_t key = {0};
    const int64_t start = esp_timer_get_time() / 1000;
    for (;;) {
        const int64_t now = esp_timer_get_time() / 1000;
        if (now - start >= 90000) return false;
        key_action_t action = button_sample(&key, controls_pressed(), now);
        if (action == KEY_TAP) return true;
        if (key.down && now - key.pressed_ms > 1600) return false;
        // Don't signal readiness before the initial release has been verified.
        controls_show(key.armed && (now - start - 300) % 800 < 400 ? mode : KEY_NONE);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static bool send_lamp_pair(void)
{
    uint8_t frame[31];
    lamp_pair_frame(group, (uint16_t)esp_random(), frame);
    if (!completed(esp_ble_gap_config_adv_data_raw(frame, sizeof(frame)), DATA_SET) ||
        !completed(esp_ble_gap_start_advertising(&adv), ADV_ON)) return false;
    const int64_t deadline = esp_timer_get_time() + 25000000;
    puts("LAMP V1A advertising 25s, power on the lamp now");
    controls_show(KEY_LAMP);
    button_t stop = {0};
    while (esp_timer_get_time() < deadline) {
        if (button_sample(&stop, controls_pressed(), esp_timer_get_time() / 1000) == KEY_TAP) {
            puts("LAMP stop requested");
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!completed(esp_ble_gap_stop_advertising(), ADV_OFF)) return false;
    puts("LAMP transmission finished, no lamp acknowledgement");
    return true;
}

void remote_check_boot(bool v1a, uint32_t group_id, bool controls_ready)
{
    uint32_t selected = esp_reset_reason() == ESP_RST_SW ? request : 0;
    request = 0;
    if (!v1a) return;
    if (selected == LISTEN_REQUEST) {
        remote_listen();
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(150));
        esp_restart();
        return;
    }
    if (!controls_ready || (selected != REMOTE_REQUEST && selected != LAMP_REQUEST)) return;
    const bool lamp = selected == LAMP_REQUEST;
    const char *name = lamp ? "LAMP" : "REMOTE";
    group = group_id;
    events = xEventGroupCreate();
    if (!events || esp_ble_gap_register_callback(gap_event) != ESP_OK) {
        printf("ERR %s setup\n", name);
        controls_result(false);
        vTaskDelay(pdMS_TO_TICKS(1500));
    } else {
        printf("%s standby 90s, tap BOOT to start, RST to cancel\n", name);
        fflush(stdout);
        if (!button_confirmed(lamp ? KEY_LAMP : KEY_REMOTE)) {
            printf("%s cancelled\n", name);
        } else {
            if (!lamp) {
                puts("REMOTE starting, hold remote SETUP now");
                controls_show(KEY_REMOTE);
            }
            bool ok = lamp ? send_lamp_pair() : exchange();
            if (!ok) {
                // Restart promptly even if a controller stop event was lost.
                esp_ble_gap_stop_advertising();
                if (!lamp) esp_ble_gap_stop_scanning();
                printf("ERR %s exchange\n", name);
                controls_result(false);
            } else {
                // Green for the lamp means TX stopped. Only the remote sends an ACK.
                controls_result(lamp || (xEventGroupGetBits(events) & ACK));
                vTaskDelay(pdMS_TO_TICKS(1800));
            }
        }
    }
    printf("%s restarting bridge\n", name);
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(150));
    controls_show(KEY_NONE);
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_restart();
}
