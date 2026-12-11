#pragma once

#include <stddef.h>

#include "esp_err.h"

/* Command channel on the USB serial port (the console UART, where the log also goes).
 *
 * A command is one line starting with '@' followed by JSON, e.g. @{"id":1,"cmd":"info"}.
 * Every other line typed into the port is ignored, so idf.py monitor keeps working. A reply
 * is written the same way: one line, '@' then JSON. Log lines never start with '@', which is
 * how the PC app tells replies from the log. */

#define USB_LINK_LINE_MAX 4096

/* Called from the link's own task with the JSON after the '@' (NUL-terminated). */
typedef void (*usb_link_handler_t)(const char *json, size_t length);

esp_err_t usb_link_start(usb_link_handler_t handler);
/* Writes '@', json and a newline as one write, so it is not interleaved with log lines. */
void usb_link_send(const char *json);
