idf_component_register(SRCS "main.c" "command.c" "light_state.c" "zigbee.c" "zb_network.c" "zb_endpoint.c"
                            "remote_packet.c" "remote_session.c" "remote_listen.c" "bridge_filter.c"
                            "button.c" "controls.c" "board_led.c"
                            "xiaomi_packet.c" "xiaomi_radio.c" "xiaomi_session.c" "xiaomi_bridge.c"
                            "zb_reporting.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES bt esp-lampsmart-ble esp_app_format nvs_flash esp_hw_support
                                     esp_driver_uart esp_driver_usb_serial_jtag esp_driver_gpio esp_driver_rmt
                                     esp_driver_spi esp-zigbee-lib espressif__esp-zboss-lib esp_timer)

# Validate restored reports before ZBOSS 1.6.9 builds a ZCL packet.
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=zb_zcl_send_report_attr_command" "-Wl,-u,__wrap_zb_zcl_send_report_attr_command")
