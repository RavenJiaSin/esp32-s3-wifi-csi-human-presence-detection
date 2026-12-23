#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "photo_store.h"

/* Takes photos on request, keeps them in the flash partition "photos" and lists them. */

typedef struct {
    bool camera;      /* the camera answered at start-up or since */
    int count;
    int capacity;
    uint32_t latest;  /* seq of the newest photo, 0 for none */
} photos_summary_t;

void photos_start(void);
/* Queues a photo for the current walk; does not wait. */
void photos_request_walk(void);
/* Takes a photo and waits until it is saved. ESP_ERR_NOT_FOUND: no camera. */
esp_err_t photos_take(photo_info_t *info);
void photos_summary(photos_summary_t *summary);
/* One photo as a JSON object, or a page of up to limit photos older than before (0: from the
 * newest). Both return the length, or 0 if it did not fit. */
size_t photos_info_json(const photo_info_t *info, char *buffer, size_t size);
size_t photos_list_json(uint32_t before, int limit, char *buffer, size_t size);
/* JPEG size in bytes, or 0 when there is no such photo. */
size_t photos_length(uint32_t seq);
/* Reads part of a photo; ESP_ERR_NOT_FOUND once it is deleted or overwritten. */
esp_err_t photos_read(uint32_t seq, size_t offset, uint8_t *data, size_t length);
esp_err_t photos_delete(uint32_t seq);
esp_err_t photos_clear(void);
