cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET esp32c6)
set(PROJECT_VER "0.9.0")
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/.cache/esp-lampsmart-ble"
                         "${CMAKE_CURRENT_LIST_DIR}/.cache/zigbee/esp-zigbee-lib"
                         "${CMAKE_CURRENT_LIST_DIR}/.cache/zigbee/espressif__esp-zboss-lib")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lamp_c6)
