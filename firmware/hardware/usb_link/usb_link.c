#include "usb_link.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define UART_PORT CONFIG_ESP_CONSOLE_UART_NUM
#define RX_BUFFER 2048
#define TASK_STACK 4096
#define TASK_PRIORITY 5
#define COMMAND_MARK '@'

static const char *TAG = "USB_LINK";
static usb_link_handler_t on_command;
static char line[USB_LINK_LINE_MAX + 1];

static void link_task(void *arg)
{
    uint8_t chunk[128];
    size_t used = 0;
    bool overflow = false;

    (void)arg;
    for (;;) {
        /* uart_read_bytes waits until the whole length has arrived: wait for one byte, then
         * take only what is already buffered, so a short command is handled at once. */
        int received = uart_read_bytes(UART_PORT, chunk, 1, portMAX_DELAY);
        size_t buffered = 0;

        if (received == 1 && uart_get_buffered_data_len(UART_PORT, &buffered) == ESP_OK && buffered > 0) {
            int more = uart_read_bytes(UART_PORT, chunk + 1,
                                       buffered < sizeof(chunk) - 1 ? buffered : sizeof(chunk) - 1, 0);
            received += more > 0 ? more : 0;
        }

        for (int index = 0; index < received; ++index) {
            char c = (char)chunk[index];

            if (c == '\n' || c == '\r') {
                if (overflow) {
                    ESP_LOGW(TAG, "Command line longer than %d bytes ignored", USB_LINK_LINE_MAX);
                } else if (used > 1 && line[0] == COMMAND_MARK) {
                    line[used] = '\0';
                    on_command(line + 1, used - 1);
                }
                used = 0;
                overflow = false;
            } else if (used < USB_LINK_LINE_MAX) {
                line[used++] = c;
            } else {
                overflow = true;
            }
        }
    }
}

esp_err_t usb_link_start(usb_link_handler_t handler)
{
    esp_err_t err;

    if (handler == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (on_command != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    fflush(stdout);
    err = uart_driver_install(UART_PORT, RX_BUFFER, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        return err;
    }
    /* stdout through the driver: blocking, thread-safe writes. */
    uart_vfs_dev_use_driver(UART_PORT);
    on_command = handler;
    if (xTaskCreate(link_task, "usb_link", TASK_STACK, NULL, TASK_PRIORITY, NULL) != pdPASS) {
        on_command = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void usb_link_send(const char *json)
{
    size_t length;
    char *text;

    if (json == NULL) {
        return;
    }
    length = strlen(json);
    text = malloc(length + 3);
    if (text == NULL) {
        return;
    }
    text[0] = COMMAND_MARK;
    memcpy(text + 1, json, length);
    text[length + 1] = '\n';
    text[length + 2] = '\0';
    /* One call on the locked stdout stream: a log line cannot land in the middle. */
    fputs(text, stdout);
    fflush(stdout);
    free(text);
}
