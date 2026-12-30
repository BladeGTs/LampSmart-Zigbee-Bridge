#include "xiaomi_session.h"

#include <inttypes.h>
#include <stdio.h>
#include "esp_random.h"
#include "esp_timer.h"
#include "xiaomi_packet.h"
#include "xiaomi_radio.h"

#define BAR_ID_KEY "bar_id"
#define LISTEN_US (90LL * 1000000)
#define MIN_EVENTS 3

typedef struct {
    int64_t deadline;
    uint32_t id;
    unsigned raw, valid, unique;
    uint8_t seen[32];
    uint8_t last;
    bool conflict;
} capture_t;

static capture_t capture;
static uint8_t tx_counter;
static bool counter_ready;

bool xiaomi_session_active(void)
{
    return capture.deadline != 0;
}

static void end_capture(const char *reason)
{
    esp_err_t err = xiaomi_radio_stop();
    printf("BAR %s raw=%u valid=%u events=%u conflict=%d\n", reason, capture.raw,
           capture.valid, capture.unique, capture.conflict);
    capture = (capture_t){0};
    if (err != ESP_OK) printf("ERR BAR stop %s\n", esp_err_to_name(err));
}

static void expire(void)
{
    if (xiaomi_session_active() && esp_timer_get_time() >= capture.deadline)
        end_capture("timeout");
}

static void observe(xiaomi_packet_t packet)
{
    ++capture.valid;
    if (!capture.unique) capture.id = packet.id;
    if (packet.id != capture.id) {
        if (!capture.conflict) puts("ERR BAR multiple remotes, restart bar listen");
        capture.conflict = true;
        return;
    }
    // A single turn produces multiple radio copies with the same counter.
    uint8_t *seen = &capture.seen[packet.counter / 8];
    const uint8_t bit = 1U << (packet.counter % 8);
    if (*seen & bit) return;
    *seen |= bit;
    ++capture.unique;
    capture.last = packet.counter;
    printf("BAR RX id=%06" PRIx32 " seq=%u cmd=%u step=%d events=%u\n",
           packet.id, packet.counter, packet.command, (int8_t)packet.option, capture.unique);
    if (capture.unique == MIN_EVENTS && !capture.conflict)
        puts("BAR candidate ready, use bar save or bar stop");
}

void xiaomi_session_poll(void)
{
    expire();
    if (!xiaomi_session_active()) return;
    // Bound the work even in noisy 2.4 GHz environments. The hardware FIFO
    // holds three frames and the regular Zigbee/BLE loop must keep running.
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t raw[XIAOMI_RX_SIZE];
        bool available;
        esp_err_t err = xiaomi_radio_read(raw, &available);
        if (err != ESP_OK) {
            printf("ERR BAR RX %s\n", esp_err_to_name(err));
            end_capture("aborted");
            return;
        }
        if (!available) return;
        ++capture.raw;
        xiaomi_packet_t packet;
        if (xiaomi_decode(raw, sizeof(raw), &packet)) observe(packet);
    }
}

static void save_remote(nvs_handle_t settings)
{
    // Include a second remote or a failed SPI read already pending in the FIFO.
    xiaomi_session_poll();
    expire();
    if (!xiaomi_session_active() || capture.unique < MIN_EVENTS || capture.conflict) {
        puts("ERR BAR need three distinct events from one remote during bar listen");
        return;
    }
    esp_err_t err = nvs_set_u32(settings, BAR_ID_KEY, capture.id);
    if (err == ESP_OK) err = nvs_commit(settings);
    if (err != ESP_OK) {
        printf("ERR BAR save %s\n", esp_err_to_name(err));
        return;
    }
    // Keep our next counter away from the puck's immediate next steps.
    tx_counter = capture.last + 128;
    counter_ready = true;
    printf("BAR saved id=%06" PRIx32 "\n", capture.id);
    end_capture("done");
}

bool xiaomi_session_remote(nvs_handle_t settings, uint32_t *id)
{
    return nvs_get_u32(settings, BAR_ID_KEY, id) == ESP_OK && *id <= 0xffffff;
}

bool xiaomi_session_send(nvs_handle_t settings, bar_action_t action, unsigned steps)
{
    if (!steps || steps > 15 || (action == BAR_TOGGLE && steps != 1)) return false;
    if (xiaomi_session_active()) {
        puts("ERR BAR listen active, use bar save or bar stop");
        return false;
    }
    xiaomi_packet_t packet = {0};
    if (!xiaomi_session_remote(settings, &packet.id)) {
        puts("ERR BAR no usable remote, run bar listen and bar save");
        return false;
    }
    // No pairing/reset operation. Each serial command represents a single
    // intentional user action, with no automatic retries on an uncertain TX.
    switch (action) {
    case BAR_BRIGHTER: packet.command = 4; packet.option = steps; break;
    case BAR_DIMMER:   packet.command = 5; packet.option = (uint8_t)(-steps); break;
    case BAR_WARMER:   packet.command = 3; packet.option = (uint8_t)(-steps); break;
    case BAR_COOLER:   packet.command = 2; packet.option = steps; break;
    case BAR_TOGGLE:   packet.command = 1; break;
    default: puts("ERR BAR invalid command"); return false;
    }
    if (!counter_ready) {
        tx_counter = (uint8_t)esp_random();
        counter_ready = true;
    }
    packet.counter = tx_counter++;
    uint8_t frame[XIAOMI_PACKET_SIZE];
    if (!xiaomi_encode(&packet, frame)) {
        puts("ERR BAR invalid packet");
        return false;
    }
    esp_err_t err = xiaomi_radio_send(frame);
    if (err != ESP_OK) printf("ERR BAR TX %s, delivery unknown\n", esp_err_to_name(err));
    else printf("BAR TX seq=%u cmd=%u step=%d (no lamp acknowledgement)\n",
                packet.counter, packet.command, (int8_t)packet.option);
    return err == ESP_OK;
}

bool xiaomi_session_command(nvs_handle_t settings, bar_action_t action)
{
    expire();
    esp_err_t err;
    bool transmitted = false;
    switch (action) {
    case BAR_CHECK:
        err = xiaomi_radio_probe();
        if (err == ESP_OK) puts("BAR SPI OK ce=22 csn=21 sck=20 mosi=19 miso=18");
        else {
            printf("ERR BAR SPI %s\n", esp_err_to_name(err));
            if (xiaomi_session_active()) end_capture("aborted");
        }
        break;
    case BAR_STATUS: {
        uint32_t id;
        err = nvs_get_u32(settings, BAR_ID_KEY, &id);
        if (err == ESP_OK && id <= 0xffffff) printf("BAR remote=%06" PRIx32, id);
        else if (err == ESP_ERR_NVS_NOT_FOUND) printf("BAR remote=none");
        else printf("ERR BAR remote=invalid");
        printf(" listen=%d raw=%u valid=%u events=%u conflict=%d\n", xiaomi_session_active(),
               capture.raw, capture.valid, capture.unique, capture.conflict);
        break;
    }
    case BAR_LISTEN:
        if (xiaomi_session_active()) end_capture("restart");
        err = xiaomi_radio_listen(68);
        if (err != ESP_OK) printf("ERR BAR listen %s\n", esp_err_to_name(err));
        else {
            capture = (capture_t){.deadline = esp_timer_get_time() + LISTEN_US};
            puts("BAR listening ch=68 seconds=90, rotate the remote");
        }
        break;
    case BAR_STOP: end_capture("stopped"); break;
    case BAR_SAVE: save_remote(settings); break;
    default: transmitted = xiaomi_session_send(settings, action, 1); break;
    }
    fflush(stdout);
    return transmitted;
}
