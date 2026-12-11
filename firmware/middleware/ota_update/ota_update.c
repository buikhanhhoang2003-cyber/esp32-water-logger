#include "ota_update.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"

#define TASK_STACK 8192
#define CHUNK 4096
#define URL_MAX 256
#define TIMEOUT_MS 20000
/* A broken download goes on from the byte where it stopped (HTTP Range) after a pause. It gives
 * up after this many tries in a row that add nothing, or after MAX_TRIES in all. */
#define TRIES_WITHOUT_PROGRESS 5
#define MAX_TRIES 30
#define RETRY_DELAY_MS 3000

static const char *TAG = "OTA";

typedef enum {
    STEP_DONE,    /* the whole image arrived */
    STEP_RETRY,   /* the connection failed: try again from `written` */
    STEP_FATAL,   /* trying again cannot help */
} step_t;

typedef struct {
    const esp_partition_t *partition;
    esp_ota_handle_t handle;
    bool begun;
    mbedtls_sha256_context sha;
    char *buffer;
    uint32_t size;   /* size of the whole image; 0 while the server did not say */
} download_t;

#ifdef OTA_HAS_SERVER_CERT
extern const char server_cert_pem_start[] asm("_binary_server_cert_pem_start");
#endif

static _Atomic int state = OTA_UPDATE_IDLE;
static _Atomic uint32_t written;
static _Atomic uint32_t total;
static char url[URL_MAX + 1];
static uint8_t expected[32];
static char error_text[96];

static void set_error(const char *text, esp_err_t err)
{
    if (err != ESP_OK) {
        snprintf(error_text, sizeof(error_text), "%s: %s", text, esp_err_to_name(err));
    } else {
        snprintf(error_text, sizeof(error_text), "%s", text);
    }
}

/* Ends the update with error_text. */
static void give_up(void)
{
    ESP_LOGE(TAG, "Update failed: %s", error_text);
    atomic_store(&state, OTA_UPDATE_FAILED);
}

static void fail(const char *text, esp_err_t err)
{
    set_error(text, err);
    give_up();
}

/* Starts writing the image from its first byte (again). */
static esp_err_t restart_image(download_t *download)
{
    esp_err_t err;

    if (download->begun) {
        esp_ota_abort(download->handle);
        download->begun = false;
    }
    atomic_store(&written, 0);
    mbedtls_sha256_free(&download->sha);
    mbedtls_sha256_init(&download->sha);
    mbedtls_sha256_starts(&download->sha, 0);
    err = esp_ota_begin(download->partition, OTA_WITH_SEQUENTIAL_WRITES, &download->handle);
    download->begun = err == ESP_OK;
    return err;
}

/* One connection: from byte 0 (HTTP 200) or, after a break, from `written` on (HTTP 206). */
static step_t download_step(download_t *download)
{
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = TIMEOUT_MS,
        .buffer_size = 2048,
        .keep_alive_enable = true,
    };
    uint32_t from = atomic_load(&written);
    step_t step = STEP_RETRY;
    char text[48];
    esp_err_t err;
    int64_t length;
    int status;

#ifdef OTA_HAS_SERVER_CERT
    config.cert_pem = server_cert_pem_start;
#else
    config.crt_bundle_attach = esp_crt_bundle_attach;
#endif
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        set_error("bad URL", ESP_OK);
        return STEP_FATAL;
    }
    if (from > 0) {
        snprintf(text, sizeof(text), "bytes=%lu-", (unsigned long)from);
        esp_http_client_set_header(client, "Range", text);
    }
    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        set_error("cannot reach the server", err);
        goto out;
    }
    length = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    if (status == 200) {
        if (length > (int64_t)download->partition->size) {
            set_error("image larger than the app partition", ESP_OK);
            step = STEP_FATAL;
            goto out;
        }
        if (from > 0) {
            ESP_LOGW(TAG, "The server does not continue downloads: starting again from the first byte");
        }
        err = restart_image(download);
        if (err != ESP_OK) {
            set_error("cannot start writing", err);
            step = STEP_FATAL;
            goto out;
        }
        download->size = length > 0 ? (uint32_t)length : 0;
        atomic_store(&total, download->size);
        ESP_LOGI(TAG, "Writing %lld bytes from %s to partition %s", (long long)length, url,
                 download->partition->label);
    } else if (status == 206 && from > 0) {
        if (download->size != 0 && length > 0 && (uint64_t)from + (uint64_t)length != download->size) {
            set_error("the file on the server changed during the update", ESP_OK);
            step = STEP_FATAL;
            goto out;
        }
        ESP_LOGI(TAG, "Continuing the download from byte %lu", (unsigned long)from);
    } else {
        snprintf(text, sizeof(text), "server answered HTTP %d", status);
        set_error(text, ESP_OK);
        /* No answer, or a server-side problem: may pass. Anything else (404, 403...) will not. */
        step = status <= 0 || status == 408 || status == 429 || status >= 500 ? STEP_RETRY : STEP_FATAL;
        goto out;
    }
    for (;;) {
        int received = esp_http_client_read(client, download->buffer, CHUNK);
        if (received < 0) {
            set_error("download interrupted", ESP_OK);
            goto out;
        }
        if (received == 0) {
            if (esp_http_client_is_complete_data_received(client) || length <= 0) {
                step = STEP_DONE;
            } else {
                set_error("download interrupted (connection closed early)", ESP_OK);
            }
            goto out;
        }
        err = esp_ota_write(download->handle, download->buffer, (size_t)received);
        if (err != ESP_OK) {
            set_error("flash write failed", err);
            step = STEP_FATAL;
            goto out;
        }
        mbedtls_sha256_update(&download->sha, (const unsigned char *)download->buffer, (size_t)received);
        uint32_t so_far = atomic_fetch_add(&written, (uint32_t)received) + (uint32_t)received;
        if (so_far % (64 * 1024) < (uint32_t)received) {
            ESP_LOGI(TAG, "%lu bytes written", (unsigned long)so_far);
        }
    }
out:
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return step;
}

static void ota_task(void *arg)
{
    download_t download = {
        .partition = esp_ota_get_next_update_partition(NULL),
        .buffer = malloc(CHUNK),
    };
    unsigned tries = 0;
    unsigned fruitless = 0;
    uint8_t digest[32];
    esp_err_t err;

    (void)arg;
    mbedtls_sha256_init(&download.sha);
    if (download.buffer == NULL) {
        fail("out of memory", ESP_OK);
        goto done;
    }
    if (download.partition == NULL) {
        fail("no second app partition: flash the OTA partition table over USB first", ESP_OK);
        goto done;
    }
    for (;;) {
        uint32_t before = atomic_load(&written);
        step_t step = download_step(&download);

        if (step == STEP_DONE) {
            break;
        }
        if (step == STEP_FATAL) {
            give_up();
            goto done;
        }
        ++tries;
        fruitless = atomic_load(&written) > before ? 0 : fruitless + 1;
        if (fruitless >= TRIES_WITHOUT_PROGRESS || tries >= MAX_TRIES) {
            size_t used = strlen(error_text);
            snprintf(error_text + used, sizeof(error_text) - used, " (%u tries)", tries);
            give_up();
            goto done;
        }
        ESP_LOGW(TAG, "%s at byte %lu; trying again in %d s", error_text, (unsigned long)atomic_load(&written),
                 RETRY_DELAY_MS / 1000);
        vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
    }
    if (!download.begun) {
        fail("nothing was downloaded", ESP_OK);
        goto done;
    }
    if (download.size > 0 && atomic_load(&written) != download.size) {
        fail("download incomplete", ESP_OK);
        goto done;
    }
    mbedtls_sha256_finish(&download.sha, digest);
    if (memcmp(digest, expected, sizeof(digest)) != 0) {
        fail("SHA-256 of the downloaded image does not match: wrong or damaged file", ESP_OK);
        goto done;
    }
    err = esp_ota_end(download.handle);
    download.begun = false;
    if (err != ESP_OK) {
        fail(err == ESP_ERR_OTA_VALIDATE_FAILED ? "not a valid ESP32 firmware image" : "finishing the image failed",
             err == ESP_ERR_OTA_VALIDATE_FAILED ? ESP_OK : err);
        goto done;
    }
    err = esp_ota_set_boot_partition(download.partition);
    if (err != ESP_OK) {
        fail("cannot select the new firmware", err);
        goto done;
    }
    ESP_LOGW(TAG, "Update written to %s after %u interrupted tries; it runs after the restart",
             download.partition->label, tries);
    atomic_store(&state, OTA_UPDATE_DONE);

done:
    if (download.begun) {
        esp_ota_abort(download.handle);
    }
    mbedtls_sha256_free(&download.sha);
    free(download.buffer);
    vTaskDelete(NULL);
}

esp_err_t ota_update_start(const char *source, const uint8_t sha256[32])
{
    int idle = OTA_UPDATE_IDLE;
    int failed = OTA_UPDATE_FAILED;

    if (source == NULL || sha256 == NULL || strlen(source) > URL_MAX ||
        (strncmp(source, "http://", 7) != 0 && strncmp(source, "https://", 8) != 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_compare_exchange_strong(&state, &idle, OTA_UPDATE_RUNNING) &&
        !atomic_compare_exchange_strong(&state, &failed, OTA_UPDATE_RUNNING)) {
        return ESP_ERR_INVALID_STATE;
    }
    snprintf(url, sizeof(url), "%s", source);
    memcpy(expected, sha256, sizeof(expected));
    error_text[0] = '\0';
    atomic_store(&written, 0);
    atomic_store(&total, 0);
    if (xTaskCreate(ota_task, "ota", TASK_STACK, NULL, 4, NULL) != pdPASS) {
        atomic_store(&state, OTA_UPDATE_IDLE);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

ota_update_state_t ota_update_state(void)
{
    return (ota_update_state_t)atomic_load(&state);
}

const char *ota_update_state_name(ota_update_state_t value)
{
    switch (value) {
    case OTA_UPDATE_RUNNING:
        return "running";
    case OTA_UPDATE_DONE:
        return "done";
    case OTA_UPDATE_FAILED:
        return "failed";
    default:
        return "idle";
    }
}

void ota_update_progress(uint32_t *done, uint32_t *size)
{
    *done = atomic_load(&written);
    *size = atomic_load(&total);
}

const char *ota_update_error(void)
{
    return atomic_load(&state) == OTA_UPDATE_FAILED ? error_text : "";
}

bool ota_update_pending_verify(void)
{
    esp_ota_img_states_t image_state;
    const esp_partition_t *running = esp_ota_get_running_partition();

    return running != NULL && esp_ota_get_state_partition(running, &image_state) == ESP_OK &&
           image_state == ESP_OTA_IMG_PENDING_VERIFY;
}

void ota_update_mark_valid(void)
{
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();

    if (err == ESP_OK) {
        ESP_LOGW(TAG, "New firmware confirmed: no rollback");
    } else {
        ESP_LOGE(TAG, "Confirming the firmware failed: %s", esp_err_to_name(err));
    }
}

void ota_update_rollback(void)
{
    ESP_LOGE(TAG, "New firmware not confirmed within %d s: returning to the previous one", OTA_UPDATE_VERIFY_S);
    esp_ota_mark_app_invalid_rollback_and_reboot();
}

const char *ota_update_running_partition(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();

    return running != NULL ? running->label : "?";
}
