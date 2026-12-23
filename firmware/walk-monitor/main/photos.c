#include "photos.h"

#include <inttypes.h>
#include <stdlib.h>

#include "camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "json.h"
#include "monitor.h"

static const char *TAG = "photos";

#define PARTITION_SUBTYPE 0x40
#define TAKE_TIMEOUT_MS 12000  /* the camera driver gives up on a frame after 4 s, twice */

typedef struct {
    photo_reason_t reason;
    uint32_t ticket;  /* 0 when nobody waits */
} request_t;

static QueueHandle_t s_requests;
static QueueHandle_t s_results;
static SemaphoreHandle_t s_lock;  /* guards the store */
static photo_store_t s_store;
static uint32_t s_boot_seq;       /* first photo since this start */
static volatile bool s_camera;

typedef struct {
    uint32_t ticket;
    esp_err_t err;
    photo_info_t info;
} result_t;

/* ---- flash ---- */

static bool flash_read(void *ctx, uint32_t offset, void *data, size_t length)
{
    return esp_partition_read(ctx, offset, data, length) == ESP_OK;
}

static bool flash_write(void *ctx, uint32_t offset, const void *data, size_t length)
{
    return esp_partition_write(ctx, offset, data, length) == ESP_OK;
}

static bool flash_erase(void *ctx, uint32_t offset, size_t length)
{
    /* Sector by sector, because sensing pauses while the flash is busy. */
    for (size_t done = 0; done < length; done += PHOTO_SECTOR) {
        if (esp_partition_erase_range(ctx, offset + done, PHOTO_SECTOR) != ESP_OK) {
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}

static void open_store(void)
{
    const esp_partition_t *partition =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, PARTITION_SUBTYPE, "photos");
    int slots = partition ? (int)(partition->size / PHOTO_SLOT) : 0;
    uint32_t *seqs = calloc((size_t)slots + 1, sizeof *seqs);
    if (!slots || !seqs) {
        ESP_LOGE(TAG, "no photo storage");
        slots = 0;
    }
    photo_flash_t flash = {flash_read, flash_write, flash_erase, (void *)partition};
    photo_store_init(&s_store, flash, seqs, slots);
    s_boot_seq = s_store.last_seq + 1;
    ESP_LOGI(TAG, "%d of %d photos stored", s_store.count, s_store.slots);
}

/* ---- taking photos ---- */

static esp_err_t take(photo_reason_t reason, photo_info_t *info)
{
    int64_t start = esp_timer_get_time();
    if (!s_camera) {
        /* Try again only when someone asks, so a missing camera does not slow every walk. */
        if (reason != PHOTO_MANUAL || camera_start() != ESP_OK) {
            return ESP_ERR_NOT_FOUND;
        }
        s_camera = true;
    }
    uint8_t *jpeg = malloc(PHOTO_MAX_BYTES);
    if (!jpeg) {
        return ESP_ERR_NO_MEM;
    }
    *info = (photo_info_t){.reason = (uint8_t)reason};
    monitor_photo_info(info);
    size_t length;
    esp_err_t err = camera_take_jpeg(jpeg, PHOTO_MAX_BYTES, &length, &info->width, &info->height);
    int64_t taken = esp_timer_get_time();
    if (err == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        err = photo_store_add(&s_store, info, jpeg, length) ? ESP_OK : ESP_FAIL;
        xSemaphoreGive(s_lock);
    }
    free(jpeg);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "photo %" PRIu32 " %s, %" PRIu32 " bytes, camera %d ms, flash %d ms, heap low %u",
                 info->seq, photo_reason_name(reason), info->length, (int)((taken - start) / 1000),
                 (int)((esp_timer_get_time() - taken) / 1000),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    } else {
        ESP_LOGE(TAG, "photo failed: %s", esp_err_to_name(err));
    }
    return err;
}

static void photo_task(void *arg)
{
    (void)arg;
    for (;;) {
        request_t request;
        xQueueReceive(s_requests, &request, portMAX_DELAY);
        result_t result = {.ticket = request.ticket};
        result.err = take(request.reason, &result.info);
        if (request.ticket) {
            xQueueOverwrite(s_results, &result);
        }
    }
}

void photos_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_requests = xQueueCreate(2, sizeof(request_t));
    s_results = xQueueCreate(1, sizeof(result_t));
    open_store();
    s_camera = camera_start() == ESP_OK;
    /* Below the detection task, so compressing a photo never delays sensing. */
    xTaskCreatePinnedToCore(photo_task, "photos", 10240, NULL, 2, NULL, 1);
}

void photos_request_walk(void)
{
    request_t request = {.reason = PHOTO_WALK};
    xQueueSend(s_requests, &request, 0);
}

/* Only the web server's single task calls this. */
esp_err_t photos_take(photo_info_t *info)
{
    static uint32_t s_ticket;
    request_t request = {.reason = PHOTO_MANUAL, .ticket = ++s_ticket};
    TickType_t start = xTaskGetTickCount(), limit = pdMS_TO_TICKS(TAKE_TIMEOUT_MS);
    if (xQueueSend(s_requests, &request, limit) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    for (;;) {
        result_t result;
        TickType_t waited = xTaskGetTickCount() - start;
        if (waited >= limit || xQueueReceive(s_results, &result, limit - waited) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        if (result.ticket == request.ticket) {  /* else a photo that an earlier call gave up on */
            *info = result.info;
            return result.err;
        }
    }
}

/* ---- reading and deleting ---- */

void photos_summary(photos_summary_t *summary)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *summary = (photos_summary_t){.camera = s_camera, .count = s_store.count, .capacity = s_store.slots,
                                  .latest = photo_store_previous(&s_store, 0)};
    xSemaphoreGive(s_lock);
}

/* A photo taken before the clock was set gets its time once the clock is, until the next start. */
static time_t photo_time(const photo_info_t *info)
{
    time_t now = monitor_wall_time();
    if (info->time || !now || info->seq < s_boot_seq) {
        return (time_t)info->time;
    }
    return now - (time_t)((esp_timer_get_time() / 1000 - info->uptime_ms) / 1000);
}

static void put_info(json_t *json, const photo_info_t *info)
{
    json_put(json, "{\"seq\":%" PRIu32 ",\"time\":%lld,\"uptime_s\":%.1f,\"reason\":\"%s\",\"state\":\"%s\","
             "\"bytes\":%" PRIu32 ",\"width\":%u,\"height\":%u,\"rssi\":%d,\"packets_per_s\":%u,",
             info->seq, (long long)photo_time(info), info->uptime_ms / 1e3,
             photo_reason_name((photo_reason_t)info->reason), walk_state_name((walk_state_t)info->state),
             info->length, info->width, info->height, info->rssi, info->packets_per_s);
    json_put(json, "\"mode\":\"%s\",\"threshold_db\":%.6g,\"csi_threshold\":%.6g,",
             walk_mode_name((walk_mode_t)info->mode), info->threshold_db, info->csi_threshold);
    if (info->has_window) {
        json_put(json, "\"score\":%.4f,\"csi\":%.6f,\"walking\":%s}", info->score_db, info->csi_score,
                 info->walking ? "true" : "false");
    } else {
        json_put(json, "\"score\":null,\"csi\":null,\"walking\":null}");
    }
}

size_t photos_info_json(const photo_info_t *info, char *buffer, size_t size)
{
    json_t json = {.buffer = buffer, .size = size};
    put_info(&json, info);
    return json.overflow ? 0 : json.length;
}

size_t photos_list_json(uint32_t before, int limit, char *buffer, size_t size)
{
    json_t json = {.buffer = buffer, .size = size};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    json_put(&json, "{\"count\":%d,\"capacity\":%d,\"photos\":[", s_store.count, s_store.slots);
    uint32_t seq = photo_store_previous(&s_store, before);
    int listed = 0;
    for (; seq && listed < limit; seq = photo_store_previous(&s_store, seq)) {
        photo_info_t info;
        if (photo_store_info(&s_store, seq, &info)) {
            json_put(&json, "%s", listed++ ? "," : "");
            put_info(&json, &info);
        }
    }
    json_put(&json, "],\"more\":%s}", seq ? "true" : "false");
    xSemaphoreGive(s_lock);
    return json.overflow ? 0 : json.length;
}

size_t photos_length(uint32_t seq)
{
    photo_info_t info;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool found = photo_store_info(&s_store, seq, &info);
    xSemaphoreGive(s_lock);
    return found ? info.length : 0;
}

esp_err_t photos_read(uint32_t seq, size_t offset, uint8_t *data, size_t length)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool read = photo_store_read(&s_store, seq, offset, data, length);
    xSemaphoreGive(s_lock);
    return read ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t photos_delete(uint32_t seq)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool deleted = photo_store_delete(&s_store, seq);
    xSemaphoreGive(s_lock);
    return deleted ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t photos_clear(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool cleared = photo_store_clear(&s_store);
    xSemaphoreGive(s_lock);
    return cleared ? ESP_OK : ESP_FAIL;
}
