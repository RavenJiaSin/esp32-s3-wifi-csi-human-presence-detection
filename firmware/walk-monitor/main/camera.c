#include "camera.h"

#include <string.h>

#include "driver/i2c_master.h"
#include "esp_camera.h"
#include "esp_log.h"

static const char *TAG = "camera";

/* Replaces the camera driver's SCCB_Read, whose repeated start this sensor does not support. */
uint8_t __wrap_SCCB_Read(uint8_t address, uint8_t reg)
{
    i2c_master_bus_handle_t bus;
    i2c_master_dev_handle_t dev;
    i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = address, .scl_speed_hz = 100000,
    };
    if (i2c_master_get_bus_handle(CONFIG_SCCB_HARDWARE_I2C_PORT1, &bus) != ESP_OK ||
        i2c_master_bus_add_device(bus, &device, &dev) != ESP_OK) {
        return 0;
    }
    uint8_t value = 0;
    if (i2c_master_transmit(dev, &reg, 1, 100) != ESP_OK || i2c_master_receive(dev, &value, 1, 100) != ESP_OK) {
        value = 0;
    }
    i2c_master_bus_rm_device(dev);
    return value;
}

esp_err_t camera_start(void)
{
    /* The module's D2..D9 are the 8 data bits. */
    camera_config_t config = {
        .pin_pwdn = 38, .pin_reset = 47, .pin_xclk = 16, .pin_sccb_sda = 1, .pin_sccb_scl = 2,
        .pin_d0 = 4, .pin_d1 = 5, .pin_d2 = 6, .pin_d3 = 7,
        .pin_d4 = 8, .pin_d5 = 9, .pin_d6 = 14, .pin_d7 = 15,
        .pin_vsync = 18, .pin_href = 21, .pin_pclk = 17,
        .xclk_freq_hz = 10000000, .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_GRAYSCALE, .frame_size = FRAMESIZE_QVGA,
        .fb_count = 1, .fb_location = CAMERA_FB_IN_DRAM, .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
    };
    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "camera unavailable: %s", esp_err_to_name(err));
    }
    return err;
}

typedef struct {
    uint8_t *buffer;
    size_t size;
    size_t length;
    bool overflow;
} jpeg_t;

static size_t append(void *arg, size_t index, const void *data, size_t length)
{
    (void)index;
    jpeg_t *jpeg = arg;
    if (jpeg->overflow || length > jpeg->size - jpeg->length) {
        jpeg->overflow = true;
        return 0;
    }
    if (length) {
        memcpy(jpeg->buffer + jpeg->length, data, length);
        jpeg->length += length;
    }
    return length;
}

esp_err_t camera_take_jpeg(uint8_t *buffer, size_t size, size_t *length, uint16_t *width, uint16_t *height)
{
    /* The waiting frame dates from the previous photo; the next one is current. */
    camera_fb_t *frame = esp_camera_fb_get();
    if (frame) {
        esp_camera_fb_return(frame);
        frame = esp_camera_fb_get();
    }
    if (!frame) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = ESP_ERR_INVALID_SIZE;
    static const uint8_t qualities[] = {80, 60, 40, 20};  /* a very detailed scene may need less */
    for (size_t i = 0; i < sizeof qualities && err != ESP_OK; i++) {
        jpeg_t jpeg = {.buffer = buffer, .size = size};
        if (frame2jpg_cb(frame, qualities[i], append, &jpeg) && !jpeg.overflow && jpeg.length) {
            *length = jpeg.length;
            *width = (uint16_t)frame->width;
            *height = (uint16_t)frame->height;
            err = ESP_OK;
        }
    }
    esp_camera_fb_return(frame);
    return err;
}
