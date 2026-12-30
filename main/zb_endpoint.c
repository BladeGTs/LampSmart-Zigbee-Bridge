#include "zb_endpoint.h"

#include <stddef.h>

#include "ha/esp_zigbee_ha_standard.h"

// ESP Zigbee SDK 1.6.9 has no HA device ID constant for a tunable white light.
#define HA_COLOR_TEMPERATURE_LIGHT 0x010C
#define COLOR_MODE_TEMPERATURE 0x02
#define COLOR_CAPABILITY_TEMPERATURE (1U << 4)

static esp_zb_attribute_list_t *temperature_cluster(uint16_t mireds)
{
    // The SDK's color-dimmable preset always adds CurrentX and CurrentY.
    // Start with ClusterRevision alone and expose only temperature control.
    esp_zb_attribute_list_t *color = esp_zb_zcl_attr_list_create(ESP_ZB_ZCL_CLUSTER_ID_COLOR_CONTROL);
    if (!color) return NULL;

    uint8_t mode = COLOR_MODE_TEMPERATURE;
    uint8_t options = ESP_ZB_ZCL_COLOR_CONTROL_OPTIONS_DEFAULT_VALUE;
    uint16_t capabilities = COLOR_CAPABILITY_TEMPERATURE;
    uint16_t remaining = 0;
    uint16_t min = LIGHT_MIN_MIREDS, max = LIGHT_MAX_MIREDS;
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_REMAINING_TIME_ID, &remaining));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_ID, &mireds));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID, &mode));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_OPTIONS_ID, &options));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_ENHANCED_COLOR_MODE_ID, &mode));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_CAPABILITIES_ID, &capabilities));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MIN_MIREDS_ID, &min));
    ESP_ERROR_CHECK(esp_zb_color_control_cluster_add_attr(
        color, ESP_ZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MAX_MIREDS_ID, &max));
    return color;
}

static esp_zb_cluster_list_t *light_clusters(light_state_t initial, char *model)
{
    // The HA preset supplies Basic, Identify, Groups, Scenes and On/Off servers.
    esp_zb_on_off_light_cfg_t cfg = ESP_ZB_DEFAULT_ON_OFF_LIGHT_CONFIG();
    cfg.basic_cfg.power_source = ESP_ZB_ZCL_BASIC_POWER_SOURCE_MAINS_SINGLE_PHASE;
    cfg.on_off_cfg.on_off = initial.on;
    esp_zb_cluster_list_t *clusters = esp_zb_on_off_light_clusters_create(&cfg);
    if (!clusters) return NULL;

    esp_zb_attribute_list_t *basic = esp_zb_cluster_list_get_cluster(
        clusters, ESP_ZB_ZCL_CLUSTER_ID_BASIC, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
    if (!basic) return NULL;
    // ZCL character strings start with their length in bytes.
    static char manufacturer[] = "\x03" "DIY";
    ESP_ERROR_CHECK(esp_zb_basic_cluster_add_attr(
        basic, ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, manufacturer));
    ESP_ERROR_CHECK(esp_zb_basic_cluster_add_attr(
        basic, ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, model));

    esp_zb_level_cluster_cfg_t level_cfg = {.current_level = initial.level};
    esp_zb_attribute_list_t *level = esp_zb_level_cluster_create(&level_cfg);
    if (!level) return NULL;
    uint8_t min_level = 1, max_level = 254;
    uint8_t options = ESP_ZB_ZCL_LEVEL_CONTROL_OPTIONS_DEFAULT_VALUE;
    uint16_t remaining = 0;
    ESP_ERROR_CHECK(esp_zb_level_cluster_add_attr(
        level, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_REMAINING_TIME_ID, &remaining));
    ESP_ERROR_CHECK(esp_zb_level_cluster_add_attr(
        level, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_MIN_LEVEL_ID, &min_level));
    ESP_ERROR_CHECK(esp_zb_level_cluster_add_attr(
        level, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_MAX_LEVEL_ID, &max_level));
    ESP_ERROR_CHECK(esp_zb_level_cluster_add_attr(
        level, ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_OPTIONS_ID, &options));
    ESP_ERROR_CHECK(esp_zb_cluster_list_add_level_cluster(
        clusters, level, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE));

    esp_zb_attribute_list_t *color = temperature_cluster(initial.mireds);
    if (!color) return NULL;
    ESP_ERROR_CHECK(esp_zb_cluster_list_add_color_control_cluster(
        clusters, color, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE));
    return clusters;
}

esp_zb_ep_list_t *lamp_endpoint_create(light_state_t initial, const light_state_t *bar_initial)
{
    static char lamp_model[] = "\x0e" "C6 Lamp Bridge";
    static char bar_model[] = "\x0e" "C6 Monitor Bar";
    esp_zb_ep_list_t *endpoints = esp_zb_ep_list_create();
    if (!endpoints) return NULL;
    esp_zb_endpoint_config_t endpoint = {
        .endpoint = LAMP_ENDPOINT,
        .app_profile_id = ESP_ZB_AF_HA_PROFILE_ID,
        .app_device_id = HA_COLOR_TEMPERATURE_LIGHT,
        .app_device_version = 0,
    };
    esp_zb_cluster_list_t *lamp = light_clusters(initial, lamp_model);
    if (!lamp || esp_zb_ep_list_add_ep(endpoints, lamp, endpoint) != ESP_OK) return NULL;
    if (bar_initial) {
        // Each endpoint needs its own ZCL store, including Groups and Scenes.
        esp_zb_cluster_list_t *bar = light_clusters(*bar_initial, bar_model);
        endpoint.endpoint = BAR_ENDPOINT;
        if (!bar || esp_zb_ep_list_add_ep(endpoints, bar, endpoint) != ESP_OK) return NULL;
    }
    return endpoints;
}
