#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"
#include "sdkconfig.h"

static const char *TAG = "wifi";
static const TickType_t RETRY_DELAY = pdMS_TO_TICKS(3000);

static esp_netif_t *s_netif;
static wifi_got_ip_cb s_on_got_ip;
static volatile bool s_connected;
static uint8_t s_bssid[6];
static TimerHandle_t s_retry_timer;

static void retry_connect(TimerHandle_t timer)
{
    (void)timer;
    esp_wifi_connect();
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = data;
        s_connected = false;
        ESP_LOGW(TAG, "disconnected (reason %d), retrying", event->reason);
        xTimerStart(s_retry_timer, 0);
    } else if (id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *event = data;
        memcpy(s_bssid, event->bssid, sizeof s_bssid);
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    const ip_event_got_ip_t *event = data;
    ESP_LOGI(TAG, "got ip:" IPSTR ", gw: " IPSTR, IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
    s_connected = true;
    if (s_on_got_ip) {
        s_on_got_ip();
    }
}

void wifi_start(wifi_got_ip_cb on_got_ip)
{
    s_on_got_ip = on_got_ip;
    s_retry_timer = xTimerCreate("wifi_retry", RETRY_DELAY, pdFALSE, NULL, retry_connect);
    s_netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(s_netif, CONFIG_WALK_HOSTNAME);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    /* Same scan choices as the recorder firmware: all channels, strongest AP, any security. */
    wifi_config_t config = {
        .sta = {
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .threshold.rssi = -127,
            .threshold.authmode = WIFI_AUTH_OPEN,
        },
    };
    strlcpy((char *)config.sta.ssid, CONFIG_WALK_WIFI_SSID, sizeof config.sta.ssid);
    strlcpy((char *)config.sta.password, CONFIG_WALK_WIFI_PASSWORD, sizeof config.sta.password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* The default saves power by letting the router hold packets back, which delays both the
     * packets that are measured and the web page. The board runs from USB power. */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_LOGI(TAG, "joining \"%s\"", CONFIG_WALK_WIFI_SSID);
}

bool wifi_connected(void)
{
    return s_connected;
}

void wifi_ip(char *buffer, size_t size)
{
    esp_netif_ip_info_t info = {0};
    if (s_netif) {
        esp_netif_get_ip_info(s_netif, &info);
    }
    snprintf(buffer, size, IPSTR, IP2STR(&info.ip));
}

void wifi_gateway(uint32_t *address)
{
    esp_netif_ip_info_t info = {0};
    if (s_netif) {
        esp_netif_get_ip_info(s_netif, &info);
    }
    *address = info.gw.addr;
}

const uint8_t *wifi_bssid(void)
{
    return s_bssid;
}
