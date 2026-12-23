/* Standalone walk monitor for the ESP32-S3.
 *
 * Joins the configured 2.4 GHz network, pings the gateway at 100 Hz for Router
 * CSI, judges walking on the board with walk_core, drives the trigger output
 * and LED, takes photos into flash, and serves a monitoring page at http://<hostname>.local/. */
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "mdns.h"
#include "monitor.h"
#include "nvs_flash.h"
#include "outputs.h"
#include "photos.h"
#include "sdkconfig.h"
#include "settings.h"
#include "web.h"
#include "wifi.h"

static const char *TAG = "walk_monitor";

static void start_mdns(void)
{
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS unavailable; use the IP address");
        return;
    }
    mdns_hostname_set(CONFIG_WALK_HOSTNAME);
    mdns_instance_name_set("CSI walk monitor");
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    walk_settings_t settings;
    settings_load(&settings);
    ESP_LOGI(TAG, "mode %s, RSSI threshold %.3f dB, CSI threshold %.4f, stop after %d quiet windows, "
             "trigger GPIO%d %s",
             walk_mode_name(settings.rule.mode), settings.rule.threshold_db,
             settings.rule.csi_threshold, settings.quiet_windows, CONFIG_WALK_TRIGGER_GPIO,
             settings.trigger_enabled ? "on" : "off");

    outputs_init();
    photos_start();  /* before Wi-Fi, while a large enough block for the frame is free */
    monitor_start(&settings);
    wifi_start(monitor_on_got_ip);
    start_mdns();
    web_start();
}
