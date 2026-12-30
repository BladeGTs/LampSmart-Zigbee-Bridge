#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "command.h"
#include "controls.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_bt.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lampsmart_ble.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "remote_session.h"
#include "bridge_filter.h"
#include "zigbee.h"
#include "zb_network.h"
#include "xiaomi_bridge.h"
#include "esp_zigbee_core.h"
#include "zdo/esp_zigbee_zdo_command.h"

static const lampsmart_variant_t variants[] = {
    LAMPSMART_VARIANT_3, LAMPSMART_VARIANT_2,
    LAMPSMART_VARIANT_1A, LAMPSMART_VARIANT_1B
};

static lampsmart_ble_t light;
static lampsmart_ble_config_t cfg;
static nvs_handle_t settings;
static uint8_t variant;
static uint8_t use_mix;
static light_state_t current;
static int64_t save_at;
static bridge_filter_t filter;
static unsigned received, sent;

static void reply(bool usb, const char *msg)
{
    if (usb) {
        usb_serial_jtag_write_bytes(msg, strlen(msg), pdMS_TO_TICKS(100));
        usb_serial_jtag_write_bytes("\r\n", 2, pdMS_TO_TICKS(100));
    } else {
        puts(msg);
        fflush(stdout);
    }
}

static bool native_evening(void)
{
    return cfg.variant == LAMPSMART_VARIANT_1A && !use_mix;
}

static esp_err_t send_evening(void)
{
    if (native_evening()) return lampsmart_ble_night(light);
    return lampsmart_ble_set_levels(light, LIGHT_EVENING_CHANNEL, LIGHT_EVENING_CHANNEL);
}

// ESP-IDF returns a controller level index, not a dBm reading.
static const char *advertising_dbm(void)
{
    switch (esp_ble_tx_power_get(ESP_BLE_PWR_TYPE_ADV)) {
    case ESP_PWR_LVL_N15: return "-15";
    case ESP_PWR_LVL_N12: return "-12";
    case ESP_PWR_LVL_N9:  return "-9";
    case ESP_PWR_LVL_N6:  return "-6";
    case ESP_PWR_LVL_N3:  return "-3";
    case ESP_PWR_LVL_N0:  return "0";
    case ESP_PWR_LVL_P3:  return "3";
    case ESP_PWR_LVL_P6:  return "6";
    case ESP_PWR_LVL_P9:  return "9";
    case ESP_PWR_LVL_P12: return "12";
    case ESP_PWR_LVL_P15: return "15";
    case ESP_PWR_LVL_P18: return "18";
    case ESP_PWR_LVL_P20: return "20";
    default:              return "unknown";
    }
}

static void status(bool usb)
{
    char message[384], diagnostics[128];
    zb_network_diagnostics(diagnostics, sizeof(diagnostics));
    snprintf(message, sizeof(message), "READY lamp_c6 %s group=%08" PRIx32 " swap=%d fw=%s pairing=button zb=%s on=%d level=%u mireds=%u rx=%u tx=%u heap=%u evening=%s ble_dbm=%s adv_ms=%" PRIu32 " %s",
             variant_names[variant], cfg.group_id, cfg.reversed_channels, esp_app_get_description()->version,
             bridge_network(), current.on, current.level, current.mireds, received, sent, (unsigned)esp_get_free_heap_size(),
             native_evening() ? "moon" : "mix", advertising_dbm(), cfg.tx_duration_ms, diagnostics);
    reply(usb, message);
}

static esp_err_t configure(command_t cmd)
{
    const uint8_t next = cmd.action == CMD_VARIANT ? cmd.variant : variant;
    const bool swapped = cfg.reversed_channels ^ (cmd.action == CMD_SWAP);
    lampsmart_ble_config_t updated = cfg;
    updated.variant = variants[next];
    updated.reversed_channels = swapped;
    esp_err_t err = nvs_set_u8(settings, "profile", next | (swapped << 2));
    if (err == ESP_OK) err = nvs_commit(settings);
    if (err == ESP_OK) err = lampsmart_ble_set_config(light, &updated);
    if (err == ESP_OK) {
        cfg = updated;
        variant = next;
    }
    return err;
}

static void remember(light_state_t next)
{
    current = next;
    save_at = esp_timer_get_time() + 5000000;
}

static void poll_bridge(void)
{
    static int64_t next_slot;
    bridge_update_t input;
    static unsigned retries;
    const int64_t now = esp_timer_get_time();
    if (bridge_take_power_request()) controls_command();
    if (bridge_next(&input)) {
        ++received;
        controls_command();
        retries = 0;
        bridge_offer(&filter, input.state, current, now, input.intent);
    }
    if (bridge_due(&filter, now) && now >= next_slot) {
        light_state_t latest = filter.latest;
        const bool evening = filter.intent == BRIDGE_EVENING && latest.on && !filter.on_only;
        esp_err_t err;
        if (filter.on_only) {
            // The lamp remembers its actual mode, including the remote's night light.
            err = lampsmart_ble_turn_on(light);
        } else if (!latest.on) {
            err = lampsmart_ble_turn_off(light);
        } else if (evening) {
            err = send_evening();
        } else {
            uint8_t cold, warm;
            light_state_levels(latest, &cold, &warm);
            err = lampsmart_ble_set_levels(light, cold, warm);
        }
        if (err == ESP_OK) {
            ++sent;
            // An explicit adjustment after OFF may enqueue both ON and DIM.
            next_slot = now + (int64_t)(cfg.tx_duration_ms + 70) * 1000 *
                              (latest.on && !filter.on_only && !(evening && native_evening()) &&
                               (!current.on || sent == 1) ? 2 : 1);
            remember(latest);
            filter.pending = false;
            printf("ZB control on=%d level=%u mireds=%u BLE queued action=%s\n",
                   current.on, current.level, current.mireds,
                   filter.on_only ? "on-only" : evening ? (native_evening() ? "moon" : "mix-32-32") :
                   current.on ? "levels" : "off");
        } else if (err == ESP_ERR_TIMEOUT && retries++ < 4) {
            filter.send_at = now + 400000;
        } else {
            filter.pending = false;
            printf("ERR BLE send %s\n", esp_err_to_name(err));
        }
    }
    if (save_at && now >= save_at) {
        uint32_t packed = ((uint32_t)current.mireds << 16) | ((uint32_t)current.level << 8) | current.on;
        esp_err_t err = nvs_set_u32(settings, "requested", packed);
        if (err == ESP_OK) err = nvs_commit(settings);
        if (err != ESP_OK) printf("ERR saving state %s\n", esp_err_to_name(err));
        save_at = 0;
    }
}

static void execute(bool usb, command_t cmd)
{
    esp_err_t err;
    light_state_t next = current;
    switch (cmd.action) {
    case CMD_HELP:
        reply(usb, "status | join | v3 v2 v1a v1b | on | off | light <brightness 0-100> <warmth 0-100> | swap");
        reply(usb, "night | evening | temp | half | brighter | dimmer | warmer | cooler");
        reply(usb, "CH343 only: use-moon | use-mix | remote-mode | remote-listen");
        reply(usb, "CH343 only: announce | bar <check|listen|status|stop|save|brighter|dimmer|warmer|cooler|toggle|sync on|sync off>");
        return;
    case CMD_ANNOUNCE:
        // A device announcement leaves the network and all bindings intact.
        if (usb || !zb_network_joined() || !esp_zb_lock_acquire(pdMS_TO_TICKS(350))) {
            reply(usb, "ERR announce requires CH343 and an active Zigbee network");
            return;
        }
        bool joined = zb_network_joined() && esp_zb_bdb_dev_joined();
        if (joined) esp_zb_zdo_device_announcement_req();
        esp_zb_lock_release();
        reply(usb, joined ? "ZB announcement requested" : "ERR Zigbee disconnected");
        return;
    case CMD_BAR:
        if (usb) reply(usb, "ERR use CH343 for Xiaomi diagnostics");
        else xiaomi_bridge_command(cmd.bar);
        return;
    case CMD_USE_MOON:
    case CMD_USE_MIX: {
        if (usb || cfg.variant != LAMPSMART_VARIANT_1A || filter.pending) {
            reply(usb, "ERR evening configuration requires CH343, v1a and idle bridge");
            return;
        }
        uint8_t mode = cmd.action == CMD_USE_MIX;
        if (use_mix != mode) {
            err = nvs_set_u8(settings, "night_mix", mode);
            if (err == ESP_OK) err = nvs_commit(settings);
            if (err != ESP_OK) {
                reply(usb, "ERR saving evening mode");
                return;
            }
            use_mix = mode;
        }
        status(usb);
        return;
    }
    case CMD_REMOTE_LISTEN:
    case CMD_REMOTE_MODE:
        if (usb || cfg.variant != LAMPSMART_VARIANT_1A || filter.pending || save_at ||
            strcmp(bridge_network(), "joined") != 0) {
            reply(usb, "ERR remote diagnostics require CH343, v1a, Zigbee joined and 5s idle");
            return;
        }
        remote_prepare(cmd.action == CMD_REMOTE_LISTEN ? SESSION_LISTEN : SESSION_REMOTE);
        return;
    case CMD_JOIN:
        err = bridge_join();
        if (err == ESP_OK) {
            reply(usb, "ZB searching 60s");
            return;
        }
        break;
    case CMD_STATUS:
        status(usb);
        return;
    case CMD_VARIANT:
    case CMD_SWAP:
        err = configure(cmd);
        if (err == ESP_OK) {
            status(usb);
            return;
        }
        break;
    case CMD_ON: next.on = true; err = lampsmart_ble_turn_on(light); break;
    case CMD_OFF: next.on = false; err = lampsmart_ble_turn_off(light); break;
    case CMD_LEVELS:
        next = light_state_from_channels(cmd.cold, cmd.warm, current);
        err = lampsmart_ble_set_levels(light, cmd.cold, cmd.warm);
        break;
    case CMD_NIGHT:
        next = light_state_preset(current, cmd.action);
        err = send_evening();
        break;
    case CMD_TEMP_CYCLE: case CMD_HALF_FULL:
    case CMD_BRIGHTER: case CMD_DIMMER: case CMD_WARMER: case CMD_COOLER:
        next = light_state_preset(current, cmd.action);
        light_state_levels(next, &cmd.cold, &cmd.warm);
        err = lampsmart_ble_set_levels(light, cmd.cold, cmd.warm);
        break;
    default:
        reply(usb, "ERR invalid command, type help");
        return;
    }
    if (err == ESP_OK) {
        filter.pending = false;
        remember(next);
        if (!bridge_set_local(next)) reply(usb, "WARN Zigbee state not synchronized");
        reply(usb, "QUEUED (no lamp acknowledgement)");
    } else {
        char message[80];
        snprintf(message, sizeof(message), "ERR %s", esp_err_to_name(err));
        reply(usb, message);
    }
}

static void receive(line_t *line, bool usb)
{
    uint8_t buffer[64];
    int count = usb ? usb_serial_jtag_read_bytes(buffer, sizeof(buffer), 0)
                    : uart_read_bytes(UART_NUM_0, buffer, sizeof(buffer), 0);
    for (int i = 0; i < count; i++) {
        command_t cmd;
        if (read_command(line, buffer[i], &cmd)) execute(usb, cmd);
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        printf("ERR NVS init: %s. Flash contents preserved.\n", esp_err_to_name(err));
        return;
    }
    ESP_ERROR_CHECK(nvs_open("lamp", NVS_READWRITE, &settings));
    uint8_t profile;
    err = nvs_get_u8(settings, "profile", &profile);
    if (err == ESP_ERR_NVS_NOT_FOUND) profile = 2 | 4; // This lamp: V1A, swapped channels.
    else ESP_ERROR_CHECK(err);
    variant = profile & 3;
    err = nvs_get_u8(settings, "night_mix", &use_mix);
    if (err == ESP_ERR_NVS_NOT_FOUND) use_mix = 0;
    else ESP_ERROR_CHECK(err);

    // On the C6 esp_efuse_mac_get_default() emits an 8-byte EUI-64.
    // Read the original 6-byte factory address for a stable per-board group.
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY));
    cfg = LAMPSMART_BLE_CONFIG_DEFAULT();
    cfg.tx_duration_ms = 800U;
    cfg.group_id = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) |
                   ((uint32_t)mac[4] << 8) | mac[5];
    if (!(cfg.group_id & 0xf0ffU)) cfg.group_id |= 1U;
    cfg.variant = variants[variant];
    cfg.reversed_channels = (profile & 4) != 0;
    ESP_ERROR_CHECK(lampsmart_ble_init(&light, &cfg));
    err = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, ESP_PWR_LVL_P20);
    if (err != ESP_OK)
        printf("WARN BLE advertising power set failed: %s\n", esp_err_to_name(err));
    // The last confirmed setting before the first Zigbee upgrade was warm, 70%.
    // Never transmit a command just because the board restarted.
    current = (light_state_t){true, LIGHT_DEFAULT_LEVEL, LIGHT_MAX_MIREDS};
    uint32_t packed;
    err = nvs_get_u32(settings, "requested", &packed);
    if (err == ESP_OK) {
        uint8_t level = (packed >> 8) & 255;
        uint16_t ct = packed >> 16;
        if (level && level < 255 && ct >= LIGHT_MIN_MIREDS && ct <= LIGHT_MAX_MIREDS)
            current = (light_state_t){(packed & 1) != 0, level, ct};
    } else if (err != ESP_ERR_NVS_NOT_FOUND) ESP_ERROR_CHECK(err);

    // Keep UART0's boot console settings. Each USB connector gets its own line buffer.
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0));
    usb_serial_jtag_driver_config_t usb_config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_config));
    line_t uart_line = {0}, usb_line = {0};
    bool controls_ready = controls_init();
    remote_check_boot(cfg.variant == LAMPSMART_VARIANT_1A, cfg.group_id, controls_ready);
    bridge_start(current, xiaomi_bridge_init(settings));
    status(false);
    for (;;) {
        receive(&uart_line, false);
        receive(&usb_line, true);
        poll_bridge();
        xiaomi_bridge_poll();
        bool quiet = !filter.pending && !save_at;
        controls_poll(cfg.variant == LAMPSMART_VARIANT_1A && quiet);
        if (quiet && (!controls_ready || !controls_pressed())) zb_network_maintenance();
        vTaskDelay(xiaomi_bridge_listening() ? 1 : pdMS_TO_TICKS(20));
    }
}
