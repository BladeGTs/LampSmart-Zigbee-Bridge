#include "zb_network.h"
#include "zigbee.h"
#include "zb_endpoint.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_zigbee_core.h"
#include "freertos/FreeRTOS.h"
#include <stdatomic.h>
#include <stdio.h>

#define JOIN_WINDOW_MS 60000
#define PROBE_PERIOD_MS 60000
#define PROBE_TIMEOUT_MS 10000
#define PROBE_RETRY_MS 15000
#define STALE_LIMIT_MS 180000
#define RECOVERY_COOKIE 0x5a424c38U

static const char *TAG = "LAMP_ZB";
enum mode { BOOTING, READY, SEARCHING, JOINED, RECONNECTING, FAILED, CHECKING, SILENT };
static atomic_int network;
static atomic_uint misses, retries;
static atomic_int last_lqi = -1;
static atomic_bool restart_due;
static __NOINIT_ATTR volatile uint32_t restart_cookie;
static atomic_bool recovery_boot;
enum probe_mode { UNTESTED, PASSIVE, ACTIVE };
static atomic_int probe;

// Everything else is used exclusively by the Zigbee task or under its lock.
static uint32_t sequence, pending;
static int64_t next_probe, deadline, lost_since, retry_at;
static unsigned backoff, good_probes;
static bool timer_started;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

const char *bridge_network(void)
{
    static const char *const names[] = {
        "starting", "idle", "searching", "joined", "reconnecting", "error", "checking", "reconnecting"
    };
    return names[atomic_load(&network)];
}

bool zb_network_joined(void)
{
    // Do not discard a real command while checking a suspected outage.
    int state = network;
    return state == JOINED || state == CHECKING || state == SILENT;
}

bool zb_network_started(void)
{
    int state = network;
    return state != BOOTING && state != FAILED;
}

void zb_network_failed(void)
{
    restart_due = false;
    network = FAILED;
}

void zb_network_diagnostics(char *buffer, size_t size)
{
    static const char *const modes[] = {"pending", "passive", "active"};
    snprintf(buffer, size, "probe=%s miss=%u retries=%u lqi=%d reset=%d auto=%d uptime=%lu",
             modes[atomic_load(&probe)], atomic_load(&misses), atomic_load(&retries),
             atomic_load(&last_lqi), (int)esp_reset_reason(), (int)atomic_load(&recovery_boot),
             (unsigned long)(now_ms() / 1000));
}

void zb_network_maintenance(void)
{
    if (!restart_due || !esp_zb_lock_acquire(0)) return;
    bool stale = restart_due && network == SILENT && good_probes >= 2 &&
                 !pending && !esp_zb_bdb_is_factory_new() && esp_zb_bdb_dev_joined() &&
                 esp_zb_get_bdb_commissioning_status() != ESP_ZB_BDB_STATUS_IN_PROGRESS;
    esp_zb_lock_release();
    if (stale) {
        ESP_LOGW(TAG, "ZB coordinator silent for 180s, restarting bridge with saved network");
        restart_cookie = RECOVERY_COOKIE;
        esp_restart();
    }
}

static void steer(uint8_t unused)
{
    if (network != SEARCHING) return;
    if (esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_STEERING) != ESP_OK)
        esp_zb_scheduler_alarm(steer, 0, 1200);
}

static void end_search(uint8_t unused)
{
    if (network != SEARCHING) return;
    esp_zb_scheduler_alarm_cancel(steer, 0);
    esp_zb_bdb_cancel_steering();
    network = READY;
    ESP_LOGI(TAG, "ZB timeout, use join to retry");
}

esp_err_t bridge_join(void)
{
    if (network != READY) return ESP_ERR_INVALID_STATE;
    if (!esp_zb_lock_acquire(pdMS_TO_TICKS(350))) return ESP_ERR_TIMEOUT;
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (network == READY && esp_zb_bdb_is_factory_new() && !esp_zb_bdb_dev_joined()) {
        network = SEARCHING;
        esp_zb_scheduler_alarm(end_search, 0, JOIN_WINDOW_MS);
        esp_zb_scheduler_alarm(steer, 0, 10);
        result = ESP_OK;
    }
    esp_zb_lock_release();
    return result;
}

static void clear_pending(void)
{
    restart_due = false;
    pending = 0;
    misses = 0;
    lost_since = 0;
}

static void offline(void)
{
    clear_pending();
    network = READY;
    probe = UNTESTED;
    good_probes = backoff = 0;
    last_lqi = -1;
}

// Initialization only restores the saved network. Network steering is reserved
// for the explicit join command on a factory-new device.
static void schedule_rejoin(int64_t now)
{
    clear_pending();
    static const unsigned delay_s[] = {3, 5, 10, 20, 40, 60};
    network = RECONNECTING;
    retry_at = now + delay_s[backoff] * 1000;
    ESP_LOGW(TAG, "ZB rejoin in %us", delay_s[backoff]);
    if (backoff + 1 < sizeof(delay_s) / sizeof(*delay_s)) ++backoff;
}

static void initialize(int64_t now)
{
    // A missing callback must not stop recovery. Do not start a parallel BDB.
    retry_at = now + 30000;
    if (esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION) != ESP_OK)
        schedule_rejoin(now);
}

static void connected(void)
{
    esp_zb_scheduler_alarm_cancel(steer, 0);
    esp_zb_scheduler_alarm_cancel(end_search, 0);
    clear_pending();
    backoff = 0;
    last_lqi = -1;
    network = CHECKING;
    next_probe = now_ms() + 2000;
    ESP_LOGI(TAG, "ZB joined channel=%u endpoint=%u, checking coordinator",
             esp_zb_get_current_channel(), LAMP_ENDPOINT);
}

static void contact(int64_t now)
{
    if (network != JOINED || misses)
        ESP_LOGI(TAG, "ZB coordinator reachable, misses=%u", atomic_load(&misses));
    clear_pending();
    network = JOINED;
    next_probe = now + PROBE_PERIOD_MS;
}

void zb_network_rx(int lqi)
{
    if (network == RECONNECTING && esp_zb_bdb_dev_joined() && !esp_zb_bdb_is_factory_new())
        connected();
    if (!zb_network_joined()) return;
    if (lqi >= 0 && lqi <= 255) last_lqi = lqi;
    // A genuine HA command is better evidence than a pending probe.
    contact(now_ms());
}

static void missed(int64_t now)
{
    pending = 0;
    if (misses < 255) ++misses;
    if (misses == 1) lost_since = now;
    if (misses <= 3 || misses % 10 == 0)
        ESP_LOGW(TAG, "ZB coordinator probe missed %u", atomic_load(&misses));
    if (probe != ACTIVE) {
        // Some hubs ignore Node Descriptor. Never reboot on an unproven test.
        probe = PASSIVE;
        network = JOINED;
        next_probe = now + PROBE_PERIOD_MS;
        return;
    }
    network = misses >= 3 ? SILENT : CHECKING;
    next_probe = now + PROBE_RETRY_MS;
}

static void probe_reply(esp_zb_zdp_status_t status, uint16_t addr,
                        esp_zb_af_node_desc_t *desc, void *ctx)
{
    if (!pending || pending != (uintptr_t)ctx || !zb_network_joined()) return;
    if (status != ESP_ZB_ZDP_STATUS_SUCCESS || addr != 0 || !desc) {
        missed(now_ms());
        return;
    }
    probe = ACTIVE;
    // Even after a software restart, arm again only after two real round trips.
    if (good_probes < 2) ++good_probes;
    contact(now_ms());
}

static void check_coordinator(int64_t now)
{
    if (pending && now >= deadline) missed(now);
    if (pending) return;
    if (network == SILENT && good_probes >= 2 && now - lost_since >= STALE_LIMIT_MS) {
        restart_due = true;
        // Continue probing if the user has BOOT held or a light action is busy.
    }
    if (now < next_probe) return;
    if (++sequence == 0) ++sequence;
    pending = sequence;
    deadline = now + PROBE_TIMEOUT_MS;
    esp_zb_zdo_node_desc_req_param_t req = {.dst_nwk_addr = 0};
    esp_zb_zdo_node_desc_req(&req, probe_reply, (void *)(uintptr_t)pending);
}

static void monitor(uint8_t unused)
{
    if (network == FAILED) return;
    esp_zb_scheduler_alarm(monitor, 0, 1000);
    if (network == READY || network == SEARCHING) return;
    int64_t now = now_ms();
    if (esp_zb_get_bdb_commissioning_status() == ESP_ZB_BDB_STATUS_IN_PROGRESS) return;
    if (zb_network_joined()) {
        if (esp_zb_bdb_dev_joined()) check_coordinator(now);
        else schedule_rejoin(now);
    } else if (network == RECONNECTING && esp_zb_bdb_dev_joined() && !esp_zb_bdb_is_factory_new()) {
        connected();
    } else if (now >= retry_at) {
        ++retries;
        ESP_LOGI(TAG, "ZB initialization retry %u", atomic_load(&retries));
        initialize(now);
    }
}

void esp_zb_app_signal_handler(esp_zb_app_signal_t *s)
{
    if (!s || !s->p_app_signal) return;
    const esp_zb_app_signal_type_t sig = *s->p_app_signal;
    bool ok = s->esp_err_status == ESP_OK;
    switch (sig) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
        if (!timer_started) {
            timer_started = true;
            recovery_boot = esp_reset_reason() == ESP_RST_SW && restart_cookie == RECOVERY_COOKIE;
            restart_cookie = 0;
            if (recovery_boot) probe = ACTIVE;
            esp_zb_scheduler_alarm(monitor, 0, 1000);
            initialize(now_ms());
        }
        break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
        if (network == READY || network == SEARCHING) break;
        if (!ok) schedule_rejoin(now_ms());
        else if (esp_zb_bdb_is_factory_new()) {
            offline();
            ESP_LOGI(TAG, "ZB idle, type join for a 60s window");
        } else connected();
        break;
    case ESP_ZB_BDB_SIGNAL_STEERING:
        if (network != SEARCHING) break;
        if (ok) connected();
        else esp_zb_scheduler_alarm(steer, 0, 900);
        break;
    case ESP_ZB_BDB_SIGNAL_TC_REJOIN_DONE:
        if (network == READY || network == SEARCHING || network == FAILED) break;
        if (ok) connected();
        else schedule_rejoin(now_ms());
        break;
    case ESP_ZB_ZDO_SIGNAL_LEAVE: {
        if (!ok) break;
        esp_zb_zdo_signal_leave_params_t *params = esp_zb_app_signal_get_params(s->p_app_signal);
        if (params && params->leave_type == ESP_ZB_NWK_LEAVE_TYPE_REJOIN)
            schedule_rejoin(now_ms());
        else offline();
        ESP_LOGI(TAG, "ZB left, state=%s", bridge_network());
        break;
    }
    case ESP_ZB_NLME_STATUS_INDICATION: {
        esp_zb_zdo_signal_nwk_status_indication_params_t *p = esp_zb_app_signal_get_params(s->p_app_signal);
        if (!ok || !p) break;
        ESP_LOGW(TAG, "ZB network status=%u addr=%04x", p->status, p->network_addr);
        if (zb_network_joined() && !pending &&
            (p->status == ESP_ZB_NWK_COMMAND_STATUS_PARENT_LINK_FAILURE || p->network_addr == 0))
            next_probe = now_ms() + 1000;
        break;
    }
    case ESP_ZB_ZDO_DEVICE_UNAVAILABLE: {
        esp_zb_zdo_device_unavailable_params_t *p = esp_zb_app_signal_get_params(s->p_app_signal);
        if (!ok || !p) break;
        ESP_LOGW(TAG, "ZB unavailable addr=%04x", p->short_addr);
        if (p->short_addr == 0 && zb_network_joined() && !pending)
            next_probe = now_ms() + 1000;
        break;
    }
    default:
        if (!ok) ESP_LOGW(TAG, "ZB signal=%u status=%d", (unsigned)sig, s->esp_err_status);
        break;
    }
}
