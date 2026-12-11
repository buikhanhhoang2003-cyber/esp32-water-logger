#pragma once

/* Internal to the command modules: the handlers commands.c dispatches to. */

#include <stdbool.h>

#include "cJSON.h"
#include "commands.h"
#include "esp_err.h"

typedef struct {
    command_source_t source;
    const char *id;     /* the command's "id" as JSON text, "" when it had none */
    bool restart;       /* set by a handler: restart once the reply went out */
} command_context_t;

/* Fills `reply` and returns NULL, or returns why the command failed (a static string). */
typedef const char *(*command_handler_t)(command_context_t *context, const cJSON *request, cJSON *reply);

/* cmd_system.c */
const char *cmd_info(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_wifi_scan(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_ota(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_restart(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_factory_reset(command_context_t *context, const cJSON *request, cJSON *reply);

/* cmd_config.c */
const char *cmd_config_get(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_config_set(command_context_t *context, const cJSON *request, cJSON *reply);

/* cmd_meters.c */
const char *cmd_meter_list(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_meter_add(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_meter_delete(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_meter_set_all(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_readings(command_context_t *context, const cJSON *request, cJSON *reply);
const char *cmd_bus_scan(command_context_t *context, const cJSON *request, cJSON *reply);

/* "<what>: <esp_err_to_name(err)>" in a static buffer, for a handler to return. */
const char *command_failure(const char *what, esp_err_t err);
/* Adds the meter list as "meters"; false when out of memory. */
bool command_add_meter_list(cJSON *reply);
