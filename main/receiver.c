#include "receiver.h"
#include "lamp_ad.h"
#include "esp_gap_ble_api.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define LISTEN_SECONDS 90

typedef struct {
    uint8_t len;
    uint8_t data[31];
    int rssi;
} lamp_report_t;

enum scan_state { IDLE, PREPARING, STARTING, LISTENING, STOPPING, DONE, FAILURE };
static atomic_int state;
static atomic_uint total, nearby, matches, dropped;
static QueueHandle_t reports;
static esp_gap_ble_cb_t lamp_gap_cb;
static reply_fn write_line;
static bool output_usb, announced;
static TickType_t last_summary;
static esp_ble_scan_params_t params = {
    .scan_type = BLE_SCAN_TYPE_PASSIVE,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
    .scan_interval = 0x40,
    .scan_window = 0x40,
    .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE
};

static void gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        if (state != PREPARING) break;
        state = STARTING;
        if (param->scan_param_cmpl.status != ESP_BT_STATUS_SUCCESS ||
            esp_ble_gap_start_scanning(LISTEN_SECONDS) != ESP_OK) state = FAILURE;
        break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        if (state == STARTING)
            state = param->scan_start_cmpl.status == ESP_BT_STATUS_SUCCESS ? LISTENING : FAILURE;
        break;
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        if (state == STOPPING)
            state = param->scan_stop_cmpl.status == ESP_BT_STATUS_SUCCESS ? DONE : LISTENING;
        break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT: {
        const struct ble_scan_result_evt_param *r = &param->scan_rst;
        if (r->search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
            if (state == LISTENING || state == STOPPING) state = DONE;
            break;
        }
        if (state != LISTENING || r->search_evt != ESP_GAP_SEARCH_INQ_RES_EVT) break;
        total++;
        if (r->rssi >= -50 && r->rssi < 0) nearby++;
        if (!is_lamp_ad(r->ble_adv, r->adv_data_len)) break;
        matches++;
        lamp_report_t report = {.len = r->adv_data_len, .rssi = r->rssi};
        memcpy(report.data, r->ble_adv, report.len);
        if (xQueueSend(reports, &report, 0) != pdTRUE) dropped++;
        break;
    }
    default:
        // Bluedroid has only one GAP callback. Preserve the LampSmart TX handler.
        lamp_gap_cb(event, param);
    }
}

void receiver_init(reply_fn reply)
{
    write_line = reply;
    reports = xQueueCreate(24, sizeof(lamp_report_t));
    lamp_gap_cb = esp_ble_gap_get_callback();
    if (!lamp_gap_cb || !reports) {
        ESP_ERROR_CHECK(ESP_ERR_INVALID_STATE);
    }
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap_cb));
}

bool receiver_busy(void)
{
    return state != IDLE;
}

void receiver_start(bool usb)
{
    if (receiver_busy()) return;
    output_usb = usb;
    announced = false;
    total = nearby = matches = dropped = 0;
    state = PREPARING;
    if (esp_ble_gap_set_scan_params(&params) != ESP_OK) state = FAILURE;
}

void receiver_stop(bool usb)
{
    if (state != LISTENING) {
        write_line(usb, state == IDLE ? "RX idle" : "RX changing state");
        return;
    }
    state = STOPPING;
    if (esp_ble_gap_stop_scanning() != ESP_OK) {
        state = LISTENING;
        write_line(usb, "ERR stop failed, waiting for scan timeout");
    }
}

void receiver_poll(void)
{
    static lamp_report_t previous;
    static TickType_t last_packet;
    int current = state;
    if (current == IDLE) return;
    TickType_t now = xTaskGetTickCount();
    if (current == LISTENING && !announced) {
        announced = true;
        last_summary = now;
        previous.len = 0;
        write_line(output_usb, "RX listening passive 90s");
    }
    char text[120];
    lamp_report_t report;
    while (xQueueReceive(reports, &report, 0) == pdTRUE) {
        if (report.len == previous.len && !memcmp(previous.data, report.data, report.len) &&
            now - last_packet < pdMS_TO_TICKS(700)) continue;
        previous = report;
        last_packet = now;
        size_t pos = snprintf(text, sizeof(text), "RX lamp rssi=%d ad=", report.rssi);
        for (size_t i = 0; i < report.len; ++i)
            pos += snprintf(text + pos, sizeof(text) - pos, "%02x", report.data[i]);
        write_line(output_usb, text);
    }
    if (current == DONE || current == FAILURE || (announced && now - last_summary >= pdMS_TO_TICKS(5000))) {
        snprintf(text, sizeof(text), "RX %s total=%u close=%u matched=%u dropped=%u",
                 current == DONE ? "done" : current == FAILURE ? "error" : "stats",
                 atomic_load(&total), atomic_load(&nearby), atomic_load(&matches), atomic_load(&dropped));
        write_line(output_usb, text);
        last_summary = now;
        if (current == DONE || current == FAILURE) state = IDLE;
    }
}
