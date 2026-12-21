#include "settings.h"

#include <math.h>

#include "esp_log.h"
#include "nvs.h"
#include "walk_core.h"

static const char *TAG = "settings";
static const char *NAMESPACE = "walk";

void settings_defaults(walk_settings_t *settings)
{
    settings->threshold_db = WALK_DEFAULT_THRESHOLD_DB;
    settings->quiet_windows = WALK_DEFAULT_QUIET_WINDOWS;
    settings->trigger_enabled = true;
    settings->usb_csi = true;
}

bool settings_valid(const walk_settings_t *settings)
{
    return isfinite(settings->threshold_db) &&
           settings->threshold_db >= SETTINGS_THRESHOLD_MIN &&
           settings->threshold_db <= SETTINGS_THRESHOLD_MAX &&
           settings->quiet_windows >= SETTINGS_QUIET_MIN &&
           settings->quiet_windows <= SETTINGS_QUIET_MAX;
}

void settings_load(walk_settings_t *settings)
{
    settings_defaults(settings);
    nvs_handle_t nvs;
    if (nvs_open(NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    walk_settings_t saved = *settings;
    uint32_t threshold_udb;  /* micro-dB, so the value survives exactly */
    uint8_t quiet, trigger, usb;
    if (nvs_get_u32(nvs, "threshold_udb", &threshold_udb) == ESP_OK) {
        saved.threshold_db = threshold_udb / 1e6;
    }
    if (nvs_get_u8(nvs, "quiet", &quiet) == ESP_OK) {
        saved.quiet_windows = quiet;
    }
    if (nvs_get_u8(nvs, "trigger", &trigger) == ESP_OK) {
        saved.trigger_enabled = trigger != 0;
    }
    if (nvs_get_u8(nvs, "usb_csi", &usb) == ESP_OK) {
        saved.usb_csi = usb != 0;
    }
    nvs_close(nvs);
    if (settings_valid(&saved)) {
        *settings = saved;
    } else {
        ESP_LOGW(TAG, "saved settings out of range, using defaults");
    }
}

esp_err_t settings_save(const walk_settings_t *settings)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    uint32_t threshold_udb = (uint32_t)llround(settings->threshold_db * 1e6);
    err = nvs_set_u32(nvs, "threshold_udb", threshold_udb);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "quiet", (uint8_t)settings->quiet_windows);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "trigger", settings->trigger_enabled);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "usb_csi", settings->usb_csi);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}
