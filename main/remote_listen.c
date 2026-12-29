#include "remote_listen.h"
#include "esp_gap_ble_api.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define LISTEN_SECONDS 75
#define STATS_SECONDS 3
#define RECENT_COUNT 8

typedef struct {
    uint8_t data[31];
    uint8_t len;
    int rssi;
    int64_t time_us;
} lamp_field_t;

enum { CONFIGURED = 1, SCANNING = 2, FINISHED = 4, FAILED = 8 };
static EventGroupHandle_t events;
static QueueHandle_t reports;
static atomic_uint total, matched;
static atomic_uint rssi_bins[4];

// Count each advertisement once, without inspecting its address or contents.
// The first bin includes weak signals and unavailable RSSI (127).
static void count_signal(int rssi)
{
    unsigned bin = rssi < -70 || rssi > 20 ? 0 : rssi < -55 ? 1 : rssi < -40 ? 2 : 3;
    atomic_fetch_add_explicit(&rssi_bins[bin], 1, memory_order_relaxed);
}

static void print_stats(unsigned seconds)
{
    // Disjoint bins keep the nested counts consistent while GAP keeps scanning.
    unsigned ge40 = atomic_exchange(&rssi_bins[3], 0);
    unsigned ge55 = ge40 + atomic_exchange(&rssi_bins[2], 0);
    unsigned ge70 = ge55 + atomic_exchange(&rssi_bins[1], 0);
    unsigned all = ge70 + atomic_exchange(&rssi_bins[0], 0);
    printf("RX stats t=%us total=%u ge-70=%u ge-55=%u ge-40=%u\n",
           seconds, all, ge70, ge55, ge40);
    fflush(stdout);
}

// Each field includes its length octet and AD type. Match only lighting
// headers, never copy the rest of the advertisement into the output queue.
static bool lighting_field(const uint8_t *ad, size_t len, int rssi)
{
    if (len < 5) return false;
    const uint8_t *p = ad + 2;
    if (ad[1] == 0x03 || ad[1] == 0x16) {
        return len == 28 &&
               (!memcmp(p, "\x77\xf8\xb6\x5f\x2b\x5e\x00\xfc\x31\x51", 10) ||
                !memcmp(p, "\xf9\x08\x49\x13\xf0\x69\x25\x4e\x31\x51\xba", 11) ||
                !memcmp(p, "\xf0\x08", 2));
    }
    if (ad[1] != 0xff) return false;
    if (len == 28 && !memcmp(p, "\xf0\xff\xb6\x5f\x2b\x5e\x00\xfc\x31\x51", 10))
        return true;
    if (len == 31 && (p[0] == 0x62 || p[0] == 0x56 || p[0] == 0x55) &&
        !memcmp(p + 1, "\x55\x18\x87\x52\xb6\x5f\x2b\x5e\x00\xfc\x31\x51", 12))
        return true;
    // Short remote replies have no fixed level or trailer. 127 means RSSI unavailable.
    return (p[0] == 0xf0 || p[0] == 0xf1) && rssi >= -55 && rssi != 127;
}

static void collect(const uint8_t *data, size_t len, int rssi)
{
    static lamp_field_t recent[RECENT_COUNT];
    static unsigned next;
    if (len > 31) return;
    int64_t now = esp_timer_get_time();
    for (size_t pos = 0; pos < len && data[pos]; ) {
        const uint8_t *ad = data + pos;
        size_t size = 1U + ad[0];
        if (size > len - pos) break;
        pos += size;
        if (!lighting_field(ad, size, rssi)) continue;
        matched++;
        bool duplicate = false;
        for (size_t i = 0; i < RECENT_COUNT; ++i) {
            if (recent[i].len == size && now - recent[i].time_us < 300000 &&
                !memcmp(recent[i].data, ad, size)) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        lamp_field_t field = {.len = size, .rssi = rssi, .time_us = now};
        memcpy(field.data, ad, size);
        if (xQueueSend(reports, &field, 0) == pdTRUE)
            recent[next++ % RECENT_COUNT] = field;
    }
}

static void gap_event(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p)
{
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        xEventGroupSetBits(events, p->scan_param_cmpl.status == ESP_BT_STATUS_SUCCESS ? CONFIGURED : FAILED);
        break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        xEventGroupSetBits(events, p->scan_start_cmpl.status == ESP_BT_STATUS_SUCCESS ? SCANNING : FAILED);
        break;
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        xEventGroupSetBits(events, p->scan_stop_cmpl.status == ESP_BT_STATUS_SUCCESS ? FINISHED : FAILED);
        break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
            xEventGroupSetBits(events, FINISHED);
        } else if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
            total++;
            count_signal(p->scan_rst.rssi);
            collect(p->scan_rst.ble_adv, p->scan_rst.adv_data_len, p->scan_rst.rssi);
        }
        break;
    default: break;
    }
}

static bool completed(esp_err_t err, EventBits_t expected)
{
    if (err != ESP_OK) return false;
    EventBits_t bits = xEventGroupWaitBits(events, expected | FAILED, pdFALSE, pdFALSE,
                                          pdMS_TO_TICKS(1000));
    return (bits & (expected | FAILED)) == expected;
}

static void print_field(const lamp_field_t *field)
{
    static const char digits[] = "0123456789ABCDEF";
    char hex[2 * sizeof(field->data) + 1];
    for (size_t i = 0; i < field->len; ++i) {
        hex[2 * i] = digits[field->data[i] >> 4];
        hex[2 * i + 1] = digits[field->data[i] & 15];
    }
    hex[2 * field->len] = '\0';
    printf("RX lamp rssi=%d ad=%s\n", field->rssi, hex);
}

void remote_listen(void)
{
    esp_ble_scan_params_t params = {
        .scan_type = BLE_SCAN_TYPE_PASSIVE, .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL, .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .scan_interval = 0x40, .scan_window = 0x40,
    };
    // Keep callback resources valid through the caller's immediate restart.
    events = xEventGroupCreate();
    reports = xQueueCreate(24, sizeof(lamp_field_t));
    if (!events || !reports || esp_ble_gap_register_callback(gap_event) != ESP_OK ||
        !completed(esp_ble_gap_set_scan_params(&params), CONFIGURED)) {
        puts("ERR RX setup");
    } else {
        puts("RX listening passive 75s");
        fflush(stdout);
        if (!completed(esp_ble_gap_start_scanning(LISTEN_SECONDS), SCANNING)) {
            puts("ERR RX start");
            esp_ble_gap_stop_scanning();
        } else {
            const int64_t start = esp_timer_get_time();
            const int64_t deadline = start + (LISTEN_SECONDS + 1) * 1000000LL;
            unsigned next_report = STATS_SECONDS;
            lamp_field_t field;
            while (!(xEventGroupGetBits(events) & FINISHED) && esp_timer_get_time() < deadline) {
                if (xQueueReceive(reports, &field, pdMS_TO_TICKS(100)) == pdTRUE)
                    print_field(&field);
                unsigned seconds = (esp_timer_get_time() - start) / 1000000;
                if (seconds >= next_report && seconds < LISTEN_SECONDS) {
                    print_stats(seconds);
                    next_report = seconds + STATS_SECONDS;
                }
            }
            if (!(xEventGroupGetBits(events) & FINISHED) &&
                !completed(esp_ble_gap_stop_scanning(), FINISHED)) puts("ERR RX timeout");
            for (unsigned i = 0; i < 24 && xQueueReceive(reports, &field, 0) == pdTRUE; ++i)
                print_field(&field);
            print_stats((esp_timer_get_time() - start + 500000) / 1000000);
        }
    }
    printf("RX done total=%u matched=%u\n", atomic_load(&total), atomic_load(&matched));
    fflush(stdout);
}
