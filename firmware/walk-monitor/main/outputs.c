#include "outputs.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "led_strip.h"
#include "sdkconfig.h"

static const char *TAG = "outputs";

static led_strip_handle_t s_led;
static bool s_trigger;
static int s_last_color = -1;

void outputs_init(void)
{
    gpio_config_t trigger = {
        .pin_bit_mask = 1ULL << CONFIG_WALK_TRIGGER_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&trigger));
    gpio_set_level(CONFIG_WALK_TRIGGER_GPIO, 0);

#if CONFIG_WALK_LED_GPIO >= 0
    led_strip_config_t strip = {
        .strip_gpio_num = CONFIG_WALK_LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    led_strip_rmt_config_t rmt = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    if (led_strip_new_rmt_device(&strip, &rmt, &s_led) != ESP_OK) {
        ESP_LOGW(TAG, "RGB LED unavailable");
        s_led = NULL;
    }
#endif
}

/* Indoor brightness, about a fifth of full scale; indexed by walk_led_t. */
static void show_color(walk_led_t color)
{
    static const uint8_t rgb[][3] = {
        [WALK_LED_OFF] = {0, 0, 0},
        [WALK_LED_BLUE] = {0, 0, 60},
        [WALK_LED_WHITE] = {40, 40, 40},
        [WALK_LED_GREEN] = {0, 50, 0},
        [WALK_LED_RED] = {60, 0, 0},
        [WALK_LED_YELLOW] = {50, 35, 0},
    };
    if (!s_led || (int)color == s_last_color) {
        return;
    }
    s_last_color = color;
    led_strip_set_pixel(s_led, 0, rgb[color][0], rgb[color][1], rgb[color][2]);
    led_strip_refresh(s_led);
}

void outputs_show(walk_state_t state, bool wifi_connected, bool trigger_enabled)
{
    bool trigger = trigger_enabled && state == WALK_STATE_WALKING;
    if (trigger != s_trigger) {
        s_trigger = trigger;
        gpio_set_level(CONFIG_WALK_TRIGGER_GPIO, trigger);
    }
    show_color(walk_led_for(state, wifi_connected, esp_timer_get_time()));
}

bool outputs_trigger_active(void)
{
    return s_trigger;
}
