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

static const char *TAG = "OTA";

#ifdef OTA_HAS_SERVER_CERT
extern const char server_cert_pem_start[] asm("_binary_server_cert_pem_start");
#endif

static _Atomic int state = OTA_UPDATE_IDLE;
static _Atomic uint32_t written;
static _Atomic uint32_t total;
static char url[URL_MAX + 1];
static uint8_t expected[32];
static char error_text[96];

static void fail(const char *text, esp_err_t err)
{
    if (err != ESP_OK) {
        snprintf(error_text, sizeof(error_text), "%s: %s", text, esp_err_to_name(err));
    } else {
        snprintf(error_text, sizeof(error_text), "%s", text);
    }
    ESP_LOGE(TAG, "Update failed: %s", error_text);
    atomic_store(&state, OTA_UPDATE_FAILED);
}

static void ota_task(void *arg)
{
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = TIMEOUT_MS,
        .buffer_size = 2048,
        .keep_alive_enable = true,
    };
    const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
    esp_http_client_handle_t client = NULL;
    esp_ota_handle_t handle = 0;
    bool ota_begun = false;
    mbedtls_sha256_context sha;
    uint8_t digest[32];
    char *buffer = malloc(CHUNK);
    esp_err_t err;
    int64_t length;
    int status;

    (void)arg;
    mbedtls_sha256_init(&sha);
    if (buffer == NULL) {
        fail("out of memory", ESP_OK);
        goto done;
    }
    if (partition == NULL) {
        fail("no second app partition: flash the OTA partition table over USB first", ESP_OK);
        goto done;
    }
#ifdef OTA_HAS_SERVER_CERT
    config.cert_pem = server_cert_pem_start;
#else
    config.crt_bundle_attach = esp_crt_bundle_attach;
#endif
    client = esp_http_client_init(&config);
    if (client == NULL) {
        fail("bad URL", ESP_OK);
        goto done;
    }
    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        fail("cannot reach the server", err);
        goto done;
    }
    length = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    if (status != 200) {
        char text[40];
        snprintf(text, sizeof(text), "server answered HTTP %d", status);
        fail(text, ESP_OK);
        goto done;
    }
    if (length > (int64_t)partition->size) {
        fail("image larger than the app partition", ESP_OK);
        goto done;
    }
    atomic_store(&total, length > 0 ? (uint32_t)length : 0);
    ESP_LOGI(TAG, "Writing %lld bytes from %s to partition %s", (long long)length, url, partition->label);
    err = esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (err != ESP_OK) {
        fail("cannot start writing", err);
        goto done;
    }
    ota_begun = true;
    mbedtls_sha256_starts(&sha, 0);
    for (;;) {
        int received = esp_http_client_read(client, buffer, CHUNK);
        if (received < 0) {
            fail("download interrupted", ESP_OK);
            goto done;
        }
        if (received == 0) {
            if (esp_http_client_is_complete_data_received(client) || length <= 0) {
                break;
            }
            fail("download interrupted (connection closed early)", ESP_OK);
            goto done;
        }
        err = esp_ota_write(handle, buffer, (size_t)received);
        if (err != ESP_OK) {
            fail("flash write failed", err);
            goto done;
        }
        mbedtls_sha256_update(&sha, (const unsigned char *)buffer, (size_t)received);
        uint32_t so_far = atomic_fetch_add(&written, (uint32_t)received) + (uint32_t)received;
        if (so_far % (64 * 1024) < (uint32_t)received) {
            ESP_LOGI(TAG, "%lu bytes written", (unsigned long)so_far);
        }
    }
    if (length > 0 && atomic_load(&written) != (uint32_t)length) {
        fail("download incomplete", ESP_OK);
        goto done;
    }
    mbedtls_sha256_finish(&sha, digest);
    if (memcmp(digest, expected, sizeof(digest)) != 0) {
        fail("SHA-256 of the downloaded image does not match: wrong or damaged file", ESP_OK);
        goto done;
    }
    err = esp_ota_end(handle);
    ota_begun = false;
    if (err != ESP_OK) {
        fail(err == ESP_ERR_OTA_VALIDATE_FAILED ? "not a valid ESP32 firmware image" : "finishing the image failed",
             err == ESP_ERR_OTA_VALIDATE_FAILED ? ESP_OK : err);
        goto done;
    }
    err = esp_ota_set_boot_partition(partition);
    if (err != ESP_OK) {
        fail("cannot select the new firmware", err);
        goto done;
    }
    ESP_LOGW(TAG, "Update written to %s; it runs after the restart", partition->label);
    atomic_store(&state, OTA_UPDATE_DONE);

done:
    if (ota_begun) {
        esp_ota_abort(handle);
    }
    mbedtls_sha256_free(&sha);
    if (client != NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    free(buffer);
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
