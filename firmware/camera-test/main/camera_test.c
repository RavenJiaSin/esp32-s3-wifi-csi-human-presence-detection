/* Checks the OV7725 wiring line by line, then takes a photo and prints it over USB.
 *
 * Every round prints the chip ID, how often each signal line changed, and, when the
 * camera driver starts, one 320x240 grayscale frame as base64 between FRAME and END. */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_reg.h"

enum {
    PIN_SDA = 1, PIN_SCL = 2, PIN_XCLK = 16, PIN_PCLK = 17, PIN_VSYNC = 18, PIN_HREF = 21,
    PIN_PWDN = 38, PIN_RESET = 47,
};
#define XCLK_HZ 10000000

/* Module labels D2..D9 carry the 8-bit output; all sampled lines are below GPIO32. */
static const struct { const char *name; int pin; } LINES[] = {
    {"PCLK", PIN_PCLK}, {"VSYNC", PIN_VSYNC}, {"HREF", PIN_HREF},
    {"D2", 4}, {"D3", 5}, {"D4", 6}, {"D5", 7}, {"D6", 8}, {"D7", 9}, {"D8", 14}, {"D9", 15},
};
#define LINE_COUNT (sizeof(LINES) / sizeof(LINES[0]))

static void power_up(void)
{
    gpio_config_t out = {
        .pin_bit_mask = 1ULL << PIN_PWDN | 1ULL << PIN_RESET, .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&out));
    gpio_set_level(PIN_PWDN, 0);
    gpio_set_level(PIN_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

static void start_xclk(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = LEDC_TIMER_1, .freq_hz = XCLK_HZ, .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ledc_channel_config_t channel = {
        .gpio_num = PIN_XCLK, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_1,
        .timer_sel = LEDC_TIMER_1, .duty = 1,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

/* Reads one register the SCCB way: address write, stop, then a separate read. */
static int read_reg(i2c_master_dev_handle_t dev, uint8_t reg)
{
    uint8_t value;
    if (i2c_master_transmit(dev, &reg, 1, 100) != ESP_OK ||
        i2c_master_receive(dev, &value, 1, 100) != ESP_OK) {
        return -1;
    }
    return value;
}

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
    int value = read_reg(dev, reg);
    i2c_master_bus_rm_device(dev);
    return value < 0 ? 0 : value;
}

static int scan(int sda, int scl)
{
    i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0, .sda_io_num = sda, .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&config, &bus) != ESP_OK) {
        printf("SCCB sda=%d scl=%d bus failed\n", sda, scl);
        return 0;
    }
    esp_rom_delay_us(200);
    printf("SCCB sda=%d scl=%d idle sda=%d scl=%d\n", sda, scl, gpio_get_level(sda),
           gpio_get_level(scl));
    int found = 0;
    for (int address = 0x08; address < 0x78; address++) {
        if (i2c_master_probe(bus, address, 20) != ESP_OK) {
            continue;
        }
        found++;
        i2c_device_config_t device = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = address,
            .scl_speed_hz = 100000,
        };
        i2c_master_dev_handle_t dev;
        if (i2c_master_bus_add_device(bus, &device, &dev) == ESP_OK) {
            printf("CHIP address=0x%02x pid=0x%02x ver=0x%02x midh=0x%02x midl=0x%02x\n", address,
                   read_reg(dev, 0x0A), read_reg(dev, 0x0B), read_reg(dev, 0x1C),
                   read_reg(dev, 0x1D));
            i2c_master_bus_rm_device(dev);
        }
    }
    printf("SCCB sda=%d scl=%d devices=%d\n", sda, scl, found);
    i2c_del_master_bus(bus);
    return found;
}

/* The sensor streams after reset, so a connected line changes within a few frames. */
static void count_changes(void)
{
    uint32_t changes[LINE_COUNT] = {0}, high[LINE_COUNT] = {0}, samples = 0;
    for (size_t i = 0; i < LINE_COUNT; i++) {
        gpio_reset_pin(LINES[i].pin);
        gpio_set_direction(LINES[i].pin, GPIO_MODE_INPUT);
        gpio_set_pull_mode(LINES[i].pin, GPIO_PULLDOWN_ONLY);
    }
    uint32_t last = REG_READ(GPIO_IN_REG);
    int64_t end = esp_timer_get_time() + 500000;
    while (esp_timer_get_time() < end) {
        for (int n = 0; n < 200; n++) {
            uint32_t now = REG_READ(GPIO_IN_REG), diff = now ^ last;
            last = now;
            samples++;
            for (size_t i = 0; i < LINE_COUNT; i++) {
                changes[i] += diff >> LINES[i].pin & 1;
                high[i] += now >> LINES[i].pin & 1;
            }
        }
    }
    for (size_t i = 0; i < LINE_COUNT; i++) {
        printf("LINE %s gpio=%d changes=%lu high=%lu%%\n", LINES[i].name, LINES[i].pin,
               (unsigned long)changes[i], (unsigned long)(high[i] * 100ULL / samples));
    }
}

static void print_base64(const uint8_t *data, size_t len)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char line[77];
    int lines = 0;
    for (size_t at = 0; at < len;) {
        int n = 0;
        while (n < 76 && at < len) {
            uint32_t v = data[at] << 16 | (at + 1 < len ? data[at + 1] << 8 : 0) |
                         (at + 2 < len ? data[at + 2] : 0);
            line[n++] = digits[v >> 18];
            line[n++] = digits[v >> 12 & 63];
            line[n++] = at + 1 < len ? digits[v >> 6 & 63] : '=';
            line[n++] = at + 2 < len ? digits[v & 63] : '=';
            at += 3;
        }
        line[n] = 0;
        puts(line);
        if (++lines % 16 == 0) {
            vTaskDelay(1);
        }
    }
}

static bool start_camera(void)
{
    camera_config_t config = {
        .pin_pwdn = PIN_PWDN, .pin_reset = PIN_RESET, .pin_xclk = PIN_XCLK,
        .pin_sccb_sda = PIN_SDA, .pin_sccb_scl = PIN_SCL,
        .pin_d0 = 4, .pin_d1 = 5, .pin_d2 = 6, .pin_d3 = 7,
        .pin_d4 = 8, .pin_d5 = 9, .pin_d6 = 14, .pin_d7 = 15,
        .pin_vsync = PIN_VSYNC, .pin_href = PIN_HREF, .pin_pclk = PIN_PCLK,
        .xclk_freq_hz = XCLK_HZ, .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_GRAYSCALE, .frame_size = FRAMESIZE_QVGA,
        .fb_count = 1, .fb_location = CAMERA_FB_IN_DRAM, .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
    };
    printf("HEAP free=%u largest=%u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    esp_err_t err = esp_camera_init(&config);
    printf("CAMERA init=%s\n", esp_err_to_name(err));
    return err == ESP_OK;
}

static void take_photo(void)
{
    /* Let exposure settle and drop the frame captured before it did. */
    for (int i = 0; i < 10; i++) {
        camera_fb_t *old = esp_camera_fb_get();
        if (!old) {
            printf("PHOTO timeout\n");
            return;
        }
        esp_camera_fb_return(old);
    }
    camera_fb_t *frame = esp_camera_fb_get();
    if (!frame) {
        printf("PHOTO timeout\n");
        return;
    }
    printf("FRAME width=%u height=%u len=%u\n", (unsigned)frame->width, (unsigned)frame->height,
           (unsigned)frame->len);
    print_base64(frame->buf, frame->len);
    printf("END\n");
    esp_camera_fb_return(frame);
}

void app_main(void)
{
    bool ready = false;
    for (;;) {
        if (!ready) {
            printf("ROUND start\n");
            power_up();
            start_xclk();
            vTaskDelay(pdMS_TO_TICKS(50));
            if (!scan(PIN_SDA, PIN_SCL)) {
                scan(PIN_SCL, PIN_SDA); /* Answers only when the two wires are swapped. */
            }
            count_changes();
            ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
            gpio_reset_pin(PIN_XCLK);
            ready = start_camera();
        }
        if (ready) {
            take_photo();
        }
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}
