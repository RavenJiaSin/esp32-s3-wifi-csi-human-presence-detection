#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* OV7725 on the pins from the T09 plan, 320x240 grayscale. */
esp_err_t camera_start(void);
/* Takes a fresh photo and compresses it into buffer. ESP_ERR_TIMEOUT: no picture arrived. */
esp_err_t camera_take_jpeg(uint8_t *buffer, size_t size, size_t *length, uint16_t *width, uint16_t *height);
