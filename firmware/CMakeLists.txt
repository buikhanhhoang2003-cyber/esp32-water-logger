# The following lines of boilerplate have to be in your project's CMakeLists
# in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.22)

# Components in layers; a layer uses only the layers below it:
#   hardware/    drivers of the ESP32 peripherals and of the devices on the wires (RS485 meters, LEDs, USB UART)
#   middleware/  services that know nothing of the board wiring or of the logger (Wi-Fi, MQTT, OTA, NVS, JSON)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/hardware" "${CMAKE_CURRENT_LIST_DIR}/middleware")

# Firmware version, reported by the board ("firmware" in info, heartbeat and config) and shown by
# Smart Home Monitor before an update. Change it with: dev.bat version patch|minor|major|Vxx.xx.xx
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/version.txt" PROJECT_VER LIMIT_COUNT 1)
string(STRIP "${PROJECT_VER}" PROJECT_VER)
if(NOT PROJECT_VER MATCHES "^V[0-9][0-9][.][0-9][0-9][.][0-9][0-9]$")
    message(FATAL_ERROR "firmware/version.txt must hold a version like V01.02.03, not '${PROJECT_VER}'")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/version.txt")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)
project(water_logger)
