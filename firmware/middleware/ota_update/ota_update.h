#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Firmware update from a URL (http:// or https://), started by the "ota" command.
 *
 * The image is written to the other app partition while it downloads; a broken download goes on
 * where it stopped (HTTP Range; from the start when the server cannot), a few seconds later and
 * as long as the tries make progress. Its SHA-256 is compared
 * with the one the command gave, and only then does the board boot from it. A new image starts
 * "pending verify" (bootloader rollback): it must reach the broker and complete a read cycle
 * within OTA_UPDATE_VERIFY_S, or the board returns to the previous firmware.
 *
 * HTTPS servers are checked against the certificate bundle (public CAs) or, when the build has
 * firmware/middleware/ota_update/server_cert.pem, against that certificate (self-signed server). Over
 * plain HTTP only the SHA-256 protects the image, so it is always required. */

#define OTA_UPDATE_VERIFY_S 300

typedef enum {
    OTA_UPDATE_IDLE,
    OTA_UPDATE_RUNNING,
    OTA_UPDATE_DONE,      /* written and selected: restart to run it */
    OTA_UPDATE_FAILED,
} ota_update_state_t;

/* Starts the download in its own task. ESP_ERR_INVALID_STATE while one is running. */
esp_err_t ota_update_start(const char *url, const uint8_t sha256[32]);
ota_update_state_t ota_update_state(void);
/* "idle", "running", "done" or "failed". */
const char *ota_update_state_name(ota_update_state_t state);
/* Bytes written so far and the size the server announced (0 when unknown). */
void ota_update_progress(uint32_t *written, uint32_t *total);
/* Why the last update failed; "" otherwise. */
const char *ota_update_error(void);

/* This boot runs an update that is not confirmed yet. */
bool ota_update_pending_verify(void);
/* Confirms the running firmware: no rollback any more. */
void ota_update_mark_valid(void);
/* Returns to the previous firmware and restarts. */
void ota_update_rollback(void);
/* Label and version of the running app partition, for logs and the info command. */
const char *ota_update_running_partition(void);
