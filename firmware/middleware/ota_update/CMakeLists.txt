# server_cert.pem (optional): certificate of a self-signed HTTPS update server.
# Without it, HTTPS servers are checked against the certificate bundle (public CAs).
set(cert "${CMAKE_CURRENT_LIST_DIR}/server_cert.pem")
if(EXISTS "${cert}")
    set(embed EMBED_TXTFILES "server_cert.pem")
else()
    set(embed "")
endif()
idf_component_register(SRCS "ota_update.c" INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES app_update esp_http_client esp-tls mbedtls
    ${embed})
if(EXISTS "${cert}")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OTA_HAS_SERVER_CERT)
endif()
