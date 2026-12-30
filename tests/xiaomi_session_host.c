// Host simulation of Xiaomi training. All assertions use externally visible
// effects (radio, committed NVS value and session status), never log wording.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int esp_err_t;
typedef uint32_t nvs_handle_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NVS_NOT_FOUND = 0x1102 };
#include "xiaomi_radio.h"
#include "xiaomi_session.h"

enum { HANDLE = 88, REMOTE_A = 0xa12709, REMOTE_B = 0x0182e4 };
static int64_t clock_us = 1000000;
static uint32_t committed_id, pending_id;
static unsigned writes, commits, probes, transmissions;
static bool receiving, packet_ready, fail_start, fail_read, fail_commit;
static uint8_t fifo[XIAOMI_RX_SIZE];
static xiaomi_packet_t sent_packet;

int64_t esp_timer_get_time(void) { return clock_us; }
uint32_t esp_random(void) { return 0x764132bd; }
const char *esp_err_to_name(esp_err_t err) { return err ? "ERROR" : "OK"; }

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value)
{
    assert(handle == HANDLE && !strcmp(key, "bar_id") && value);
    if (!committed_id) return ESP_ERR_NVS_NOT_FOUND;
    *value = committed_id;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
    assert(handle == HANDLE && !strcmp(key, "bar_id"));
    ++writes;
    pending_id = value;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == HANDLE && pending_id);
    ++commits;
    if (fail_commit) return ESP_FAIL;
    committed_id = pending_id;
    return ESP_OK;
}

esp_err_t xiaomi_radio_probe(void)
{
    ++probes;
    return ESP_OK;
}

esp_err_t xiaomi_radio_listen(uint8_t channel)
{
    assert(channel == 6 || channel == 15 || channel == 43 || channel == 68);
    if (fail_start) return ESP_FAIL;
    receiving = true;
    return ESP_OK;
}

esp_err_t xiaomi_radio_read(uint8_t raw[XIAOMI_RX_SIZE], bool *available)
{
    assert(receiving);
    *available = packet_ready;
    if (fail_read) return ESP_FAIL;
    if (packet_ready) memcpy(raw, fifo, sizeof(fifo));
    packet_ready = false;
    return ESP_OK;
}

esp_err_t xiaomi_radio_stop(void)
{
    receiving = packet_ready = false;
    return ESP_OK;
}

esp_err_t xiaomi_radio_send(const uint8_t packet[XIAOMI_PACKET_SIZE])
{
    assert(!receiving && committed_id);
    assert(xiaomi_decode(packet, XIAOMI_PACKET_SIZE, &sent_packet));
    assert(sent_packet.id == committed_id);
    ++transmissions;
    return ESP_OK;
}

#include "xiaomi_session.c"

static void issue(bar_action_t action) { xiaomi_session_command(HANDLE, action); }

static void begin_listen(void)
{
    issue(BAR_LISTEN);
    assert(receiving && xiaomi_session_active());
}

static void enqueue(uint32_t id, uint8_t counter, bool corrupt)
{
    uint8_t frame[XIAOMI_PACKET_SIZE];
    assert(receiving && !packet_ready);
    assert(xiaomi_encode(&(xiaomi_packet_t){id, counter, 4, 1}, frame));
    if (corrupt) frame[16] ^= 1;
    // Simulate the five preamble bits eaten by the nRF24 address matcher.
    for (size_t i = 0; i < sizeof(frame); ++i) {
        uint8_t next = i + 1 < sizeof(frame) ? frame[i + 1] : 0;
        fifo[i] = (frame[i] << 5) | (next >> 3);
    }
    packet_ready = true;
    clock_us += 40000;
}

static void feed(uint32_t id, uint8_t counter, bool corrupt)
{
    enqueue(id, counter, corrupt);
    xiaomi_session_poll();
    assert(!packet_ready);
}

static void candidate(void)
{
    begin_listen();
    feed(REMOTE_A, 254, false);
    feed(REMOTE_A, 255, false);
    feed(REMOTE_A, 0, false);
    assert(!writes && !commits && !transmissions);
}

static void verify_manual_commands(void)
{
    const struct { bar_action_t action; uint8_t command, option; } actions[] = {
        {BAR_BRIGHTER, 4, 1}, {BAR_DIMMER, 5, 0xff}, {BAR_WARMER, 3, 0xff},
        {BAR_COOLER, 2, 1}, {BAR_TOGGLE, 1, 0}, {BAR_TOGGLE, 1, 0},
    };
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
        uint8_t previous = sent_packet.counter;
        issue(actions[i].action);
        assert(transmissions == i + 1);
        assert(!i || sent_packet.counter != previous);
        assert(sent_packet.command == actions[i].command && sent_packet.option == actions[i].option);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *test = argv[1];
    assert(!xiaomi_session_active());
    xiaomi_session_poll();
    assert(!probes && !receiving && !transmissions && !writes);
    if (!strcmp(test, "passive")) {
        issue(BAR_STATUS);
        issue(BAR_CHECK);
        assert(probes && !receiving);
        issue(BAR_BRIGHTER);
        issue(BAR_TOGGLE);
        issue(BAR_SAVE);
        committed_id = 0x01000000;
        issue(BAR_TOGGLE);
    } else if (!strcmp(test, "learn")) {
        candidate();
        feed(REMOTE_B, 1, true);
        issue(BAR_STATUS);
        issue(BAR_SAVE);
        assert(!receiving && !xiaomi_session_active());
        assert(writes == 1 && commits == 1 && committed_id == REMOTE_A && !transmissions);
        verify_manual_commands();
        return 0;
    } else if (!strcmp(test, "duplicates")) {
        begin_listen();
        feed(REMOTE_A, 1, false);
        feed(REMOTE_A, 1, false);
        feed(REMOTE_A, 2, false);
        feed(REMOTE_A, 1, false);
        feed(REMOTE_A, 3, true);
        issue(BAR_SAVE);
    } else if (!strcmp(test, "conflict") || !strcmp(test, "queued-conflict")) {
        committed_id = REMOTE_B;
        candidate();
        enqueue(REMOTE_B, 1, false);
        if (!strcmp(test, "conflict")) xiaomi_session_poll();
        issue(BAR_SAVE);
        assert(committed_id == REMOTE_B);
    } else if (!strcmp(test, "stop") || !strcmp(test, "timeout") || !strcmp(test, "expired-save")) {
        candidate();
        if (!strcmp(test, "stop")) {
            issue(BAR_STOP);
        } else {
            clock_us += 89000000;
            xiaomi_session_poll();
            assert(xiaomi_session_active());
            clock_us += 1000000;
            if (!strcmp(test, "timeout")) xiaomi_session_poll();
        }
        issue(BAR_SAVE);
        assert(!receiving && !xiaomi_session_active());
        begin_listen();
        feed(REMOTE_A, 1, false);
        issue(BAR_SAVE);
    } else if (!strcmp(test, "manual")) {
        committed_id = REMOTE_B;
        issue(BAR_INVALID);
        begin_listen();
        issue(BAR_TOGGLE);
        issue(BAR_BRIGHTER);
        assert(receiving && xiaomi_session_active() && !transmissions);
        issue(BAR_STOP);
        verify_manual_commands();
        assert(!writes && !commits);
        return 0;
    } else if (!strcmp(test, "listen-error") || !strcmp(test, "read-error")) {
        fail_start = !strcmp(test, "listen-error");
        fail_read = !fail_start;
        issue(BAR_LISTEN);
        xiaomi_session_poll();
        assert(!receiving && !xiaomi_session_active());
        issue(BAR_SAVE);
    } else if (!strcmp(test, "storage-error")) {
        candidate();
        fail_commit = true;
        issue(BAR_SAVE);
        issue(BAR_STOP);
        issue(BAR_TOGGLE);
        assert(writes == 1 && commits == 1 && !committed_id && !transmissions);
        return 0;
    } else {
        assert(false);
    }
    assert(!writes && !commits && !transmissions);
}
