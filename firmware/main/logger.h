#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "device_config.h"
#include "telemetry.h"

/* State shared by the main loop (main.c) and the command handler (commands.c). Both run in the
 * main task only: commands are queued by the USB and MQTT tasks and run between read cycles,
 * so nothing here needs a lock. */

typedef enum {
    COMMAND_FROM_USB,
    COMMAND_FROM_MQTT,
} command_source_t;

typedef struct {
    char device_id[33];
    device_config_t config;                      /* saved settings; Wi-Fi/broker ones apply after restart */
    meter_reading_t readings[METER_MAX_COUNT];   /* last reading of config.meters[i] */
    bool bus_ready;                              /* RS485 UART initialized */
    bool network_pending;                        /* saved Wi-Fi/broker settings differ from the running ones */
    /* Requests from commands, carried out by the main loop after the reply went out: */
    bool meters_changed;                         /* reset readings and rescan the bus */
    bool rescan;                                 /* ask every listed address again */
    bool publish_config;                         /* publish the retained configuration */
    bool restart;
    /* Where the running firmware update was asked for, to report how it ended. */
    command_source_t ota_source;
    char ota_id[24];                             /* the command's "id" as JSON, "" when it had none */
} logger_t;

extern logger_t logger;

const char *logger_reset_reason(void);
int64_t logger_uptime_s(void);
/* Wall-clock time; false while SNTP has not set the clock. */
bool logger_clock(int64_t *epoch_s);

/* Runs one JSON command and returns the JSON reply (release with telemetry_free()), or NULL
 * when out of memory. Wi-Fi and broker settings, Wi-Fi scans and factory reset are refused
 * over MQTT. */
char *commands_run(const char *json, command_source_t source);
/* The retained configuration document: settings without passwords and the meter list. */
char *commands_config_document(void);
