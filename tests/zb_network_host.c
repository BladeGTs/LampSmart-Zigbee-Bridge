// The firmware owns scheduling and transitions. Only the SDK and radio are fake.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __NOINIT_ATTR
#define pdMS_TO_TICKS(ms) (ms)
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
typedef int esp_err_t, esp_zb_zdp_status_t, esp_zb_app_signal_type_t, esp_zb_ep_list_t;
enum {
    ESP_OK = 0, ESP_FAIL, ESP_ERR_INVALID_STATE, ESP_ERR_TIMEOUT, ESP_RST_SW,
    ESP_ZB_BDB_STATUS_IN_PROGRESS, ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP,
    ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START, ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT,
    ESP_ZB_BDB_SIGNAL_STEERING, ESP_ZB_BDB_SIGNAL_TC_REJOIN_DONE,
    ESP_ZB_ZDO_SIGNAL_LEAVE, ESP_ZB_NLME_STATUS_INDICATION, ESP_ZB_ZDO_DEVICE_UNAVAILABLE,
    ESP_ZB_NWK_COMMAND_STATUS_PARENT_LINK_FAILURE, ESP_ZB_NWK_LEAVE_TYPE_REJOIN,
    ESP_ZB_BDB_MODE_INITIALIZATION = 0, ESP_ZB_BDB_MODE_NETWORK_STEERING = 2,
    ESP_ZB_ZDP_STATUS_SUCCESS = 0, ESP_ZB_ZDP_STATUS_TIMEOUT = 0x85,
};
typedef struct { int *p_app_signal; int esp_err_status; } esp_zb_app_signal_t;
typedef struct { uint8_t leave_type; } esp_zb_zdo_signal_leave_params_t;
typedef struct { uint8_t status; uint16_t network_addr; } esp_zb_zdo_signal_nwk_status_indication_params_t;
typedef struct { uint16_t short_addr; } esp_zb_zdo_device_unavailable_params_t;
typedef struct { uint16_t dst_nwk_addr; } esp_zb_zdo_node_desc_req_param_t;
typedef struct { int type; } esp_zb_af_node_desc_t;

static int64_t clock_ms;
static int initializations, steering, cancels, resets, reset_reason, probe_count;
static bool factory, attached, busy, init_error, lock_held, lock_blocked;
static void *signal_data;
static int64_t esp_timer_get_time(void) { return clock_ms * 1000; }
static int esp_reset_reason(void) { return reset_reason; }
static void esp_restart(void) { assert(!lock_held); ++resets; }
static bool esp_zb_bdb_dev_joined(void) { return attached; }
static bool esp_zb_bdb_is_factory_new(void) { return factory; }
static int esp_zb_get_bdb_commissioning_status(void)
{
    return busy ? ESP_ZB_BDB_STATUS_IN_PROGRESS : 0;
}
static bool esp_zb_lock_acquire(int timeout)
{
    assert(!lock_held);
    return lock_held = !lock_blocked;
}
static void esp_zb_lock_release(void) { assert(lock_held); lock_held = false; }
static void *esp_zb_app_signal_get_params(int *id) { return signal_data; }
static int esp_zb_bdb_start_top_level_commissioning(uint8_t mode)
{
    assert(!busy);
    if (mode == ESP_ZB_BDB_MODE_INITIALIZATION) {
        ++initializations;
        return init_error ? ESP_FAIL : ESP_OK;
    }
    assert(mode == ESP_ZB_BDB_MODE_NETWORK_STEERING && factory && !attached);
    ++steering;
    return ESP_OK;
}
static void esp_zb_bdb_cancel_steering(void) { ++cancels; }

typedef void (*alarm_fn)(uint8_t);
typedef struct { alarm_fn fn; uint8_t arg; int64_t due; } alarm_entry;
static alarm_entry alarms[12];
static void esp_zb_scheduler_alarm(alarm_fn fn, uint8_t arg, unsigned delay)
{
    assert(delay);
    for (unsigned i = 0; i < sizeof alarms / sizeof *alarms; ++i) {
        if (alarms[i].fn) continue;
        alarms[i] = (alarm_entry){fn, arg, clock_ms + delay};
        return;
    }
    assert(false);
}
static void esp_zb_scheduler_alarm_cancel(alarm_fn fn, uint8_t arg)
{
    for (unsigned i = 0; i < sizeof alarms / sizeof *alarms; ++i)
        if (alarms[i].fn == fn && alarms[i].arg == arg) alarms[i].fn = NULL;
}
static void advance(int ms)
{
    int64_t until = clock_ms + ms;
    for (;;) {
        alarm_entry *next = NULL;
        for (unsigned i = 0; i < sizeof alarms / sizeof *alarms; ++i)
            if (alarms[i].fn && alarms[i].due <= until && (!next || alarms[i].due < next->due))
                next = &alarms[i];
        if (!next) break;
        alarm_entry event = *next;
        next->fn = NULL;
        clock_ms = event.due;
        event.fn(event.arg);
    }
    clock_ms = until;
}

typedef void (*response_fn)(int, uint16_t, esp_zb_af_node_desc_t *, void *);
static response_fn respond;
static void *request;
static esp_zb_af_node_desc_t descriptor;
static void esp_zb_zdo_node_desc_req(esp_zb_zdo_node_desc_req_param_t *req,
                                     response_fn cb, void *ctx)
{
    assert(req->dst_nwk_addr == 0 && attached && !factory && !busy);
    assert(cb && ctx && ctx != request);
    request = ctx;
    respond = cb;
    ++probe_count;
}

#include "zb_network.c"

static void emit(int id, int status, void *payload)
{
    esp_zb_app_signal_t signal = {&id, status};
    signal_data = payload;
    esp_zb_app_signal_handler(&signal);
    signal_data = NULL;
}
static void state(const char *name) { assert(!strcmp(bridge_network(), name)); }
static void diag(const char *expected)
{
    char text[180];
    zb_network_diagnostics(text, sizeof text);
    assert(strstr(text, expected));
}
static void boot(void)
{
    state("starting");
    assert(!zb_network_started() && bridge_join() == ESP_ERR_INVALID_STATE);
    emit(ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP, ESP_OK, NULL);
    emit(ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP, ESP_OK, NULL);
    assert(initializations == 1 && !steering);
}
static void saved(void)
{
    boot();
    attached = true;
    emit(ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT, ESP_OK, NULL);
    state("checking");
    assert(zb_network_joined() && zb_network_started());
    assert(bridge_join() == ESP_ERR_INVALID_STATE);
    advance(1999);
    assert(!probe_count);
    advance(1);
    assert(probe_count == 1);
}
static void success(void)
{
    assert(respond && request);
    respond(ESP_ZB_ZDP_STATUS_SUCCESS, 0, &descriptor, request);
    state("joined");
    diag("probe=active miss=0 ");
}
static void timeout(void) { respond(ESP_ZB_ZDP_STATUS_TIMEOUT, 0xffff, NULL, request); }
static void armed(void)
{
    saved();
    success();
    advance(59999);
    assert(probe_count == 1);
    advance(1);
    assert(probe_count == 2);
    success();
}
static void quiet(int seconds)
{
    for (int i = 0; i < seconds; ++i) {
        advance(1000);
        zb_network_maintenance();
        assert(!resets && !steering);
    }
}
static void stale(void)
{
    armed();
    advance(60000);
    timeout();
    state("checking");
    diag("miss=1 ");
    advance(15000);
    timeout();
    state("checking");
    diag("miss=2 ");
    advance(15000);
    timeout();
    state("reconnecting");
    diag("miss=3 ");
    assert(zb_network_joined());
    // Drop every remaining callback. No reset until 180 s after the first miss.
    quiet(149);
    advance(1000);
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    const char *test = argv[1];
    if (!strcmp(test, "steer")) {
        factory = true;
        boot();
        emit(ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START, ESP_OK, NULL);
        quiet(300);
        state("idle");
        lock_blocked = true;
        assert(bridge_join() == ESP_ERR_TIMEOUT);
        lock_blocked = false;
        assert(bridge_join() == ESP_OK && bridge_join() == ESP_ERR_INVALID_STATE);
        state("searching");
        advance(10);
        assert(steering == 1);
        emit(ESP_ZB_BDB_SIGNAL_STEERING, ESP_FAIL, NULL);
        advance(900);
        assert(steering == 2);
        advance(60000);
        state("idle");
        assert(cancels == 1 && !probe_count);
        emit(ESP_ZB_BDB_SIGNAL_STEERING, ESP_OK, NULL);
        state("idle");
        assert(bridge_join() == ESP_OK);
        advance(10);
        factory = false;
        attached = true;
        emit(ESP_ZB_BDB_SIGNAL_STEERING, ESP_OK, NULL);
        advance(3000); // Steering can finish between two one-second monitor ticks.
        success();
        advance(58000);
        state("joined");
        assert(steering == 3 && cancels == 1);
    } else if (!strcmp(test, "passive")) {
        saved();
        quiet(22000);
        state("joined");
        diag("probe=passive miss=255 ");
        assert(probe_count > 255 && initializations == 1);
        zb_network_rx(172);
        diag("miss=0 ");
        diag("lqi=172 ");
        advance(60000);
        success();
    } else if (!strcmp(test, "probes")) {
        armed();
        advance(60000);
        void *old = request;
        advance(9999);
        state("joined");
        advance(1);
        state("checking");
        diag("miss=1 ");
        advance(15000);
        respond(0, 0, &descriptor, old);
        state("checking");
        respond(0, 7, &descriptor, request);
        diag("miss=2 ");
        advance(15000);
        respond(0, 0, NULL, request);
        state("reconnecting");
        advance(15000);
        success();
        advance(60000);
        zb_network_rx(215);
        timeout();
        diag("miss=0 ");
        diag("lqi=215 ");
        zb_network_rx(-1);
        zb_network_rx(256);
        diag("lqi=215 ");
        state("joined");
    } else if (!strcmp(test, "warnings")) {
        armed();
        esp_zb_zdo_device_unavailable_params_t dev = {.short_addr = 4};
        emit(ESP_ZB_ZDO_DEVICE_UNAVAILABLE, ESP_OK, &dev);
        advance(2000);
        assert(probe_count == 2);
        dev.short_addr = 0;
        emit(ESP_ZB_ZDO_DEVICE_UNAVAILABLE, ESP_OK, &dev);
        advance(1000);
        assert(probe_count == 3);
        esp_zb_zdo_signal_nwk_status_indication_params_t p = {
            .status = ESP_ZB_NWK_COMMAND_STATUS_PARENT_LINK_FAILURE, .network_addr = 12};
        emit(ESP_ZB_NLME_STATUS_INDICATION, ESP_OK, &p);
        advance(1000);
        assert(probe_count == 3);
        success();
        emit(ESP_ZB_NLME_STATUS_INDICATION, ESP_OK, &p);
        advance(1000);
        assert(probe_count == 4);
        success();
    } else if (!strcmp(test, "unarmed")) {
        saved();
        success();
        quiet(600);
        state("reconnecting");
    } else if (!strcmp(test, "restart")) {
        stale();
        lock_blocked = true;
        zb_network_maintenance();
        lock_blocked = false;
        busy = true;
        zb_network_maintenance();
        busy = false;
        assert(!resets);
        zb_network_maintenance();
        assert(resets == 1);
        printf("%u\n", (unsigned)restart_cookie);
    } else if (!strcmp(test, "auto") || !strcmp(test, "cold")) {
        assert(argc == 3);
        restart_cookie = strtoul(argv[2], NULL, 10);
        if (!strcmp(test, "auto")) reset_reason = ESP_RST_SW;
        saved();
        assert(!restart_cookie);
        diag(reset_reason ? "auto=1 " : "auto=0 ");
        quiet(600);
        state(reset_reason ? "reconnecting" : "joined");
        zb_network_rx(96);
        state("joined");
        diag("lqi=96 ");
    } else if (!strcmp(test, "cancel")) {
        stale();
        zb_network_rx(158);
        zb_network_maintenance();
        assert(!resets);
        state("joined");
        diag("miss=0 ");
        diag("lqi=158 ");
    } else if (!strcmp(test, "backoff")) {
        boot();
        emit(ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT, ESP_FAIL, NULL);
        init_error = true;
        int waits[] = {3, 5, 10, 20, 40, 60, 60};
        for (int i = 0; i < 7; ++i) {
            state("reconnecting");
            advance(waits[i] * 1000 - 1);
            assert(initializations == i + 1);
            advance(1);
            assert(initializations == i + 2);
        }
        diag("retries=7 ");
        attached = true;
        init_error = false;
        emit(ESP_ZB_BDB_SIGNAL_TC_REJOIN_DONE, ESP_OK, NULL);
        advance(2000);
        success();
        attached = false;
        emit(ESP_ZB_BDB_SIGNAL_TC_REJOIN_DONE, ESP_FAIL, NULL);
        advance(3000);
        assert(initializations == 9);
    } else if (!strcmp(test, "busy")) {
        boot();
        busy = true;
        quiet(180);
        assert(initializations == 1);
        busy = false;
        advance(1000);
        assert(initializations == 2);
        advance(29999);
        assert(initializations == 2);
        advance(1);
        assert(initializations == 3);
        attached = true;
        emit(ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT, ESP_OK, NULL);
        advance(2000);
        success();
    } else if (!strcmp(test, "leave")) {
        saved();
        esp_zb_zdo_signal_leave_params_t p = {.leave_type = ESP_ZB_NWK_LEAVE_TYPE_REJOIN};
        attached = false;
        emit(ESP_ZB_ZDO_SIGNAL_LEAVE, ESP_OK, &p);
        respond(0, 0, &descriptor, request);
        state("reconnecting");
        advance(3000);
        assert(initializations == 2);
        attached = true;
        emit(ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT, ESP_OK, NULL);
        advance(2000);
        success();
        p.leave_type = 0;
        attached = false;
        factory = true;
        emit(ESP_ZB_ZDO_SIGNAL_LEAVE, ESP_OK, &p);
        emit(ESP_ZB_BDB_SIGNAL_TC_REJOIN_DONE, ESP_OK, NULL);
        emit(ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT, ESP_FAIL, NULL);
        zb_network_rx(98);
        quiet(600);
        state("idle");
        diag("lqi=-1 ");
        assert(initializations == 2 && probe_count == 2);
    } else if (!strcmp(test, "local")) {
        armed();
        attached = false;
        advance(1000);
        state("reconnecting");
        assert(!zb_network_joined());
        attached = true;
        advance(1000);
        state("checking");
        advance(2000);
        success();
        attached = false;
        advance(1000);
        attached = true;
        zb_network_rx(204);
        state("joined");
        diag("lqi=204 ");
        assert(initializations == 1);
    } else if (!strcmp(test, "failure")) {
        stale();
        zb_network_failed();
        quiet(300);
        state("error");
        assert(!zb_network_started() && !zb_network_joined());
    } else {
        assert(false);
    }
    assert(!lock_held);
    if (strcmp(test, "steer")) assert(!steering);
    if (strcmp(test, "restart")) assert(!resets);
    return 0;
}
