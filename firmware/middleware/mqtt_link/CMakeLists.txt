idf_component_register(SRCS "mqtt_link.c" INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES mqtt mbedtls esp-tls freertos)
