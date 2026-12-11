idf_component_register(SRCS "usb_link.c" INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES esp_driver_uart vfs)
