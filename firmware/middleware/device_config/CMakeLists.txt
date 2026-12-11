idf_component_register(SRCS "device_config.c" INCLUDE_DIRS "."
    REQUIRES meter esp_common
    PRIV_REQUIRES nvs_flash)
