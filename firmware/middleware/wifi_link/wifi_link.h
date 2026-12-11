#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Wi-Fi station.
 *
 * The driver always starts, so networks can be scanned before one is configured; with an SSID
 * it connects and keeps reconnecting, logging why each attempt failed. Call after
 * esp_netif_init() and esp_event_loop_create_default(). */

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;
    const char *auth;   /* "open", "wpa2", "wpa3", "enterprise", ... */
} wifi_link_ap_t;

/* ssid "" or NULL: start the driver for scans only. */
esp_err_t wifi_link_start(const char *ssid, const char *password);
/* on: Wi-Fi power save off, for the most throughput (a firmware download); off: back to the
 * default modem sleep. */
void wifi_link_full_speed(bool on);
/* Signal strength of the access point; false while not connected. */
bool wifi_link_rssi(int *rssi);
/* Dotted IPv4 address; false while there is none. */
bool wifi_link_ip(char out[16]);
/* Blocking scan (a few seconds), strongest networks first, each SSID once. Interrupts a
 * connection attempt in progress and resumes it afterwards; an established connection stays up. */
esp_err_t wifi_link_scan(wifi_link_ap_t aps[], size_t capacity, size_t *count);
