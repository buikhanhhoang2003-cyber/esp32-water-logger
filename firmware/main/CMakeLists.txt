idf_component_register(
    SRCS "main.c" "device.c" "settings.c" "meters.c" "records.c" "network.c" "firmware_update.c"
         "commands.c" "cmd_system.c" "cmd_config.c" "cmd_meters.c"
    PRIV_REQUIRES
        ddsu666 device_config meter meter_bus modbus mqtt_link ota_update record_queue status_led telemetry
        usb_link wifi_link
        esp_app_format esp_event esp_netif esp_timer json nvs_flash)
