"""Run the passive scanner with synthetic GAP events and a simulated clock."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
HOST = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>

#define pdMS_TO_TICKS(ms) (ms)
enum {
    ESP_OK, BLE_SCAN_TYPE_PASSIVE, BLE_ADDR_TYPE_PUBLIC, BLE_SCAN_FILTER_ALLOW_ALL,
    BLE_SCAN_DUPLICATE_DISABLE, ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT,
    ESP_GAP_BLE_SCAN_START_COMPLETE_EVT, ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT,
    ESP_GAP_BLE_SCAN_RESULT_EVT, ESP_GAP_SEARCH_INQ_CMPL_EVT, ESP_GAP_SEARCH_INQ_RES_EVT,
    ESP_BT_STATUS_SUCCESS = 0, pdTRUE = 1, pdFALSE = 0,
};
typedef int esp_err_t, esp_gap_ble_cb_event_t;
typedef struct {
    int scan_type, own_addr_type, scan_filter_policy, scan_duplicate, scan_interval, scan_window;
} esp_ble_scan_params_t;
typedef struct {
    struct { int status; } scan_param_cmpl, scan_start_cmpl, scan_stop_cmpl;
    struct { int search_evt, rssi; const uint8_t *ble_adv; uint8_t adv_data_len; } scan_rst;
} esp_ble_gap_cb_param_t;
typedef unsigned EventBits_t;
typedef EventBits_t *EventGroupHandle_t;
typedef void *QueueHandle_t;
static unsigned bits, ms;
static size_t report_size;
static uint8_t queued[128];
static int pending;
static void (*callback)(int, esp_ble_gap_cb_param_t *);
static int64_t esp_timer_get_time(void) { return INT64_C(5000000000) + ms * 1000; }
#define xEventGroupCreate() (&bits)
#define xEventGroupSetBits(e, b) (*(e) |= (b))
#define xEventGroupGetBits(e) (*(e))
#define xEventGroupWaitBits(e, mask, clear, all, ms) (*(e) & (mask))
static int esp_ble_gap_register_callback(void (*cb)(int, esp_ble_gap_cb_param_t *))
{
    callback = cb;
    return ESP_OK;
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
    assert(p->scan_duplicate == BLE_SCAN_DUPLICATE_DISABLE);
    return complete(ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT);
}
static int esp_ble_gap_start_scanning(int seconds)
{
    assert(seconds == 75);
    return complete(ESP_GAP_BLE_SCAN_START_COMPLETE_EVT);
}
static int esp_ble_gap_stop_scanning(void) { assert(0); return -1; }
static QueueHandle_t xQueueCreate(int depth, size_t size)
{
    assert(depth > 0 && size <= sizeof queued);
    report_size = size;
    return queued;
}
static int xQueueSend(QueueHandle_t q, const void *item, int wait)
{
    assert(!pending && !wait);
    memcpy(q, item, report_size);
    return pending = 1;
}
static void ad(int rssi, const uint8_t *data, size_t len)
{
    esp_ble_gap_cb_param_t p = {.scan_rst = {ESP_GAP_SEARCH_INQ_RES_EVT, rssi, data, len}};
    callback(ESP_GAP_BLE_SCAN_RESULT_EVT, &p);
}
static int xQueueReceive(QueueHandle_t q, void *out, int wait)
{
    if (!pending && wait) {
        ms += wait;
        const uint8_t name[] = {4, 9, 'A', 'B', 'C'};
        if (ms == 100) {
            const int signals[] = {-127, -71, -70, -56, -55, -41, -40, 0, 20, 127};
            for (unsigned i = 0; i < sizeof signals / sizeof signals[0]; ++i)
                ad(signals[i], name, sizeof name);
        }
        if (ms == 2900) ad(-50, name, 2); // Truncated field, still an advertisement.
        if (ms == 3100 || ms == 3200) {
            const uint8_t reply[] = {4, 9, 'A', 'B', 'C', 7, 0xff, 0xf1, 0xff, 0x47, 0xff, 0xfe, 2};
            ad(-50, reply, sizeof reply);
        }
        if (ms == 74900) ad(-30, name, sizeof name);
        if (ms == 75000) {
            esp_ble_gap_cb_param_t p = {.scan_rst.search_evt = ESP_GAP_SEARCH_INQ_CMPL_EVT};
            callback(ESP_GAP_BLE_SCAN_RESULT_EVT, &p);
        }
    }
    if (!pending) return pdFALSE;
    memcpy(out, q, report_size);
    pending = 0;
    return pdTRUE;
}
#include "remote_listen.c"
int main(void) { remote_listen(); assert(ms == 75000); }
"""


class TestRemoteStats(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            for header in ("esp_gap_ble_api.h", "esp_timer.h", "freertos/FreeRTOS.h",
                           "freertos/event_groups.h", "freertos/queue.h"):
                (path / header).parent.mkdir(exist_ok=True)
                (path / header).touch()
            exe = path / "scan"
            subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                            "-I", temp, "-I", "main", "-x", "c", "-", "-o", str(exe)],
                           input=HOST, text=True, cwd=ROOT, check=True)
            cls.lines = subprocess.check_output([str(exe)], text=True, timeout=3).splitlines()

    def test_windows_before_filter(self):
        counts = {3: (11, 8, 6, 3), 6: (2, 2, 2, 0), 75: (1, 1, 1, 1)}
        expected = []
        for t in range(3, 76, 3):
            total, a, b, c = counts.get(t, (0, 0, 0, 0))
            expected.append(f"RX stats t={t}s total={total} ge-70={a} ge-55={b} ge-40={c}")
        self.assertEqual([s for s in self.lines if s.startswith("RX stats ")], expected)

    def test_no_extra_payloads_and_existing_dedup(self):
        self.assertEqual([s for s in self.lines if not s.startswith("RX stats ")], [
            "RX listening passive 75s",
            "RX lamp rssi=-50 ad=07FFF1FF47FFFE02",
            "RX done total=14 matched=2",
        ])


if __name__ == "__main__":
    unittest.main()
