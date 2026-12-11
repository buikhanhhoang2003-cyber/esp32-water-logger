#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "commands.h"
#include "esp_err.h"

/* Firmware updates on top of ota_update: who asked for one, reporting how it ended, restarting
 * into the new firmware and confirming it (or going back to the previous one). Main task only. */

/* Warns when this boot runs a firmware that is still on trial. */
void firmware_update_boot(void);
/* Starts downloading `url`; the end is reported to `source` as
 * {"id":<request_id>,"cmd":"ota","event":"done"|"failed",...}. request_id is the command's "id"
 * as JSON text, or "" when it had none. */
esp_err_t firmware_update_start(const char *url, const uint8_t sha256[32], command_source_t source,
                                const char *request_id);
/* An update is downloading. The logger then sends nothing and runs no command (they wait in
 * the queue), so the download has the connection and the CPU to itself; meters are still read
 * and records queued. The end is still reported (firmware_update_poll). */
bool firmware_update_busy(void);
/* Call regularly: reports a finished update and restarts into it; confirms a firmware on trial
 * once the logger works (broker reached when one is set, a read cycle done), or returns to the
 * previous firmware when it does not in time. */
void firmware_update_poll(void);
