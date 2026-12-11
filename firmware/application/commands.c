#include "commands.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "command_handlers.h"
#include "device.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "network.h"
#include "settings.h"
#include "telemetry.h"
#include "usb_link.h"

#define QUEUE_LENGTH 8

typedef struct {
    command_source_t source;
    char *text;
} message_t;

typedef struct {
    const char *name;
    command_handler_t handler;
    bool usb_only;
} command_t;

static const command_t command_table[] = {
    {"info", cmd_info, false},
    {"config_get", cmd_config_get, false},
    {"config_set", cmd_config_set, false},   /* Wi-Fi and broker fields over USB only: checked there */
    {"meter_list", cmd_meter_list, false},
    {"meter_add", cmd_meter_add, false},
    {"meter_delete", cmd_meter_delete, false},
    {"meter_set_all", cmd_meter_set_all, false},
    {"readings", cmd_readings, false},
    {"bus_scan", cmd_bus_scan, false},
    {"wifi_scan", cmd_wifi_scan, true},
    {"restart", cmd_restart, false},
    {"factory_reset", cmd_factory_reset, true},
    {"ota", cmd_ota, false},
};

static const char *TAG = "COMMANDS";
static QueueHandle_t queue;

static void on_usb(const char *json, size_t length)
{
    commands_post(COMMAND_FROM_USB, json, length);
}

esp_err_t commands_init(void)
{
    queue = xQueueCreate(QUEUE_LENGTH, sizeof(message_t));
    if (queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = usb_link_start(on_usb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB command channel unavailable: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

void commands_post(command_source_t source, const char *json, size_t length)
{
    message_t message = {.source = source, .text = malloc(length + 1)};

    if (message.text == NULL) {
        ESP_LOGE(TAG, "Command dropped: out of memory");
        return;
    }
    memcpy(message.text, json, length);
    message.text[length] = '\0';
    if (queue == NULL || xQueueSend(queue, &message, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Command dropped: %d commands already waiting", QUEUE_LENGTH);
        free(message.text);
    }
}

void commands_send(command_source_t to, const char *json, bool wait_ack)
{
    if (to == COMMAND_FROM_USB) {
        usb_link_send(json);
    } else if (network_reply(json, wait_ack) != ESP_OK) {
        ESP_LOGW(TAG, "Reply not sent over MQTT");
    }
}

static const command_t *find(const char *name)
{
    for (size_t index = 0; index < sizeof(command_table) / sizeof(command_table[0]); ++index) {
        if (strcmp(name, command_table[index].name) == 0) {
            return &command_table[index];
        }
    }
    return NULL;
}

/* The reply echoes "id" and "cmd" so the sender can match it to its request. */
static char *execute(const char *json, command_context_t *context)
{
    cJSON *request = cJSON_Parse(json);
    cJSON *reply = cJSON_CreateObject();
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(request, "cmd");
    const command_t *command = NULL;
    const char *error = NULL;
    char *id_text = NULL;
    char *text = NULL;

    if (reply == NULL) {
        cJSON_Delete(request);
        return NULL;
    }
    if (cJSON_IsNumber(id) || cJSON_IsString(id)) {
        cJSON_AddItemToObject(reply, "id", cJSON_Duplicate(id, false));
        id_text = cJSON_PrintUnformatted(id);
    }
    context->id = id_text != NULL ? id_text : "";
    if (cJSON_IsString(name)) {
        cJSON_AddStringToObject(reply, "cmd", name->valuestring);
        command = find(name->valuestring);
    }
    if (!cJSON_IsObject(request)) {
        error = "not a JSON object";
    } else if (!cJSON_IsString(name)) {
        error = "missing \"cmd\"";
    } else if (command == NULL) {
        error = "unknown command";
    } else if (command->usb_only && context->source != COMMAND_FROM_USB) {
        error = "only available over USB (Smart Home Monitor)";
    } else {
        error = command->handler(context, request, reply);
    }
    if (cJSON_AddBoolToObject(reply, "ok", error == NULL) != NULL &&
        (error == NULL || cJSON_AddStringToObject(reply, "error", error) != NULL)) {
        text = cJSON_PrintUnformatted(reply);
    }
    context->id = "";
    cJSON_free(id_text);
    cJSON_Delete(reply);
    cJSON_Delete(request);
    return text;
}

static void handle(message_t *message)
{
    command_context_t context = {.source = message->source, .id = ""};
    char *reply;

    /* Never log a password that a config_set carries. */
    ESP_LOGI(TAG, "Over %s: %.120s", message->source == COMMAND_FROM_USB ? "USB" : "MQTT",
             strstr(message->text, "password") == NULL ? message->text : "(contains a password, not logged)");
    reply = execute(message->text, &context);
    free(message->text);
    if (reply != NULL) {
        commands_send(message->source, reply, false);
        cJSON_free(reply);
    }
    network_publish_config();
    if (context.restart) {
        device_restart("on request");
    }
}

void commands_run(uint32_t wait_ms)
{
    message_t message;
    TickType_t wait = pdMS_TO_TICKS(wait_ms);

    while (xQueueReceive(queue, &message, wait) == pdTRUE) {
        handle(&message);
        wait = 0;
    }
}

const char *command_failure(const char *what, esp_err_t err)
{
    static char text[96];

    snprintf(text, sizeof(text), "%s: %s", what, esp_err_to_name(err));
    return text;
}

bool command_add_meter_list(cJSON *reply)
{
    cJSON *list = telemetry_meter_list_json(settings()->meters, settings()->meter_count);

    if (list == NULL || !cJSON_AddItemToObject(reply, "meters", list)) {
        cJSON_Delete(list);
        return false;
    }
    return true;
}
