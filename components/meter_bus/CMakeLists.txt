idf_component_register(SRCS "meter_bus.c" INCLUDE_DIRS "."
    REQUIRES meter telemetry
    PRIV_REQUIRES ddsu666 modbus esp_timer)
