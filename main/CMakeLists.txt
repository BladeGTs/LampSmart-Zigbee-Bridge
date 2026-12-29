idf_component_register(SRCS "main.c" "command.c" "light_state.c" "zigbee.c" "zb_network.c" "zb_endpoint.c"
                            "remote_packet.c" "remote_session.c" "remote_listen.c" "bridge_filter.c"
                            "button.c" "controls.c" "board_led.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES bt esp-lampsmart-ble esp_app_format nvs_flash esp_hw_support
                                     esp_driver_uart esp_driver_usb_serial_jtag esp_driver_gpio esp_driver_rmt esp-zigbee-lib esp_timer)
