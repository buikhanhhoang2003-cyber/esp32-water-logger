idf_component_register(SRCS "main.c" "commands.c" PRIV_REQUIRES
    ddsu666 device_config modbus meter meter_bus record_queue status_led telemetry logger_mqtt ota_update usb_link
    esp_app_format esp_event esp_netif esp_timer json nvs_flash)
