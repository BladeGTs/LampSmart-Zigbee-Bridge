#include "controls.h"
#include "board_led.h"
#include "remote_session.h"
#include "zigbee.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>

#define BOOT_PIN GPIO_NUM_9
#define RESULT_MS 1800

static bool enabled, command_seen;
static int64_t result_until, watch_until;

bool controls_init(void)
{
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << BOOT_PIN, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    enabled = gpio_config(&input) == ESP_OK && board_led_init() && board_led_set(0, 0, 0);
    if (!enabled) puts("WARN BOOT controls unavailable, continuing normal bridge");
    return enabled;
}

bool controls_pressed(void)
{
    return gpio_get_level(BOOT_PIN) == 0;
}

void controls_show(key_action_t stage)
{
    switch (stage) {
    case KEY_LAMP:   board_led_set(255, 160, 0); break;
    case KEY_REMOTE: board_led_set(195, 0, 255); break;
    case KEY_ZIGBEE: board_led_set(0, 0, 255); break;
    case KEY_CANCEL: board_led_set(255, 0, 0); break;
    default:         board_led_set(0, 0, 0); break;
    }
}

void controls_result(bool success)
{
    board_led_set(success ? 0 : 255, success ? 255 : 0, 0);
    result_until = esp_timer_get_time() / 1000 + RESULT_MS;
}

void controls_command(void)
{
    command_seen = true;
}

// Fade updates may arrive faster than the LED can blink. Never extend a pulse
// or replay an update hidden by the button, a manual result, or a fault.
static bool command_pulse(int64_t now, bool blocked)
{
    static int64_t until, next;
    if (blocked) {
        until = 0;
    } else if (command_seen && now >= next) {
        until = now + 160;
        next = now + 1000;
    }
    command_seen = false;
    return now < until;
}

typedef enum { LINK_OFF, LINK_BLUE, LINK_RED, LINK_GREEN } link_color_t;

// Track transitions even while the button owns the LED. A successful routine
// check should not light up a dark room or repeat a manual confirmation.
static link_color_t link_color(const char *state, int64_t now)
{
    static int64_t since, green_until;
    static bool announced;
    static const char *previous;
    if (!previous || strcmp(state, previous)) {
        previous = state; // bridge_network() returns static strings.
        since = now;
        if (!strcmp(state, "joined")) {
            green_until = announced ? 0 : now + RESULT_MS;
            announced = true;
        } else if (strcmp(state, "checking")) {
            announced = false;
        }
    }
    if (!strcmp(state, "joined")) return now < green_until ? LINK_GREEN : LINK_OFF;
    if (!strcmp(state, "error")) return LINK_RED;
    if ((now - since) % 2000 < 160) {
        if (!strcmp(state, "checking")) return LINK_BLUE;
        if (!strcmp(state, "reconnecting")) return LINK_RED;
    }
    return LINK_OFF;
}

static void check_network(int64_t now)
{
    const char *state = bridge_network();
    if (!strcmp(state, "joined")) {
        puts("BOOT Zigbee joined, keeping network");
        controls_result(true);
    } else if (now < watch_until && (!strcmp(state, "searching") ||
               !strcmp(state, "checking") || !strcmp(state, "reconnecting"))) {
        controls_show(now % 800 < 400 ? KEY_ZIGBEE : KEY_NONE);
        return;
    } else {
        printf("BOOT Zigbee state=%s, no reset\n", state);
        controls_result(false);
    }
    watch_until = 0;
}

void controls_poll(bool allow_ble)
{
    static button_t key;
    static const char *const labels[] = {
        [KEY_LAMP] = "lamp yellow", [KEY_REMOTE] = "remote purple",
        [KEY_ZIGBEE] = "Zigbee blue", [KEY_CANCEL] = "cancel red",
    };
    if (!enabled) return;
    int64_t now = esp_timer_get_time() / 1000;
    link_color_t color = link_color(bridge_network(), now);
    key_action_t previous = key.preview;
    key_action_t action = button_sample(&key, controls_pressed(), now);
    bool pulse = command_pulse(now, key.raw || key.down || previous != KEY_NONE ||
                               watch_until || now < result_until || color == LINK_RED);
    if (previous != key.preview) {
        controls_show(key.preview);
        if (key.preview != KEY_NONE) {
            result_until = watch_until = 0;
            printf("BOOT preview %s\n", labels[key.preview]);
        }
    }
    if (key.preview != KEY_NONE) return;
    if (action >= KEY_LAMP) {
        // A delayed sample spanning a threshold must never launch an unseen mode.
        if (action == KEY_CANCEL || action != previous) {
            puts("BOOT cancelled");
            return;
        }
        if (action == KEY_ZIGBEE) {
            // Only factory-new devices can start steering. Never leave a saved network.
            if (!strcmp(bridge_network(), "idle") && bridge_join() != ESP_OK) {
                controls_result(false);
                return;
            }
            watch_until = now + 60500;
        } else if (allow_ble && strcmp(bridge_network(), "searching") != 0) {
            remote_prepare(action == KEY_LAMP ? SESSION_LAMP : SESSION_REMOTE);
        } else {
            puts("BOOT busy or unsupported profile, retry after 5s idle");
            controls_result(false);
        }
    }
    if (watch_until) check_network(now);
    else if (pulse) board_led_set(0, 255, 255);
    else if (now >= result_until) {
        // Keep the first five seconds of a hold dark before the first preview.
        if (key.raw || key.down) color = LINK_OFF;
        board_led_set(color == LINK_RED ? 255 : 0, color == LINK_GREEN ? 255 : 0,
                      color == LINK_BLUE ? 255 : 0);
    }
}
