#include "settings.h"

#include <math.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "settings";
static const char *NAMESPACE = "walk";
/* "csi_thr_e6" held the threshold of an earlier CSI score, which means nothing for this one. */
static const char *CSI_THRESHOLD_KEY = "csi_amp_thr_e6";

void settings_defaults(walk_settings_t *settings)
{
    settings->rule.threshold_db = WALK_DEFAULT_THRESHOLD_DB;
    settings->rule.csi_threshold = WALK_DEFAULT_CSI_THRESHOLD;
    settings->rule.mode = WALK_DEFAULT_MODE;
    settings->quiet_windows = WALK_DEFAULT_QUIET_WINDOWS;
    settings->trigger_enabled = true;
    settings->usb_csi = true;
    settings->auto_photo = true;
}

bool settings_valid(const walk_settings_t *settings)
{
    const walk_rule_t *rule = &settings->rule;
    return isfinite(rule->threshold_db) &&
           rule->threshold_db >= SETTINGS_THRESHOLD_MIN &&
           rule->threshold_db <= SETTINGS_THRESHOLD_MAX &&
           isfinite(rule->csi_threshold) &&
           rule->csi_threshold >= SETTINGS_CSI_THRESHOLD_MIN &&
           rule->csi_threshold <= SETTINGS_CSI_THRESHOLD_MAX &&
           rule->mode >= WALK_MODE_BOTH && rule->mode <= WALK_MODE_CSI &&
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
    uint32_t csi_threshold_e6;
    uint8_t mode, quiet, trigger, usb, photo;
    if (nvs_get_u32(nvs, "threshold_udb", &threshold_udb) == ESP_OK) {
        saved.rule.threshold_db = threshold_udb / 1e6;
    }
    if (nvs_get_u32(nvs, CSI_THRESHOLD_KEY, &csi_threshold_e6) == ESP_OK) {
        saved.rule.csi_threshold = csi_threshold_e6 / 1e6;
    }
    if (nvs_get_u8(nvs, "mode", &mode) == ESP_OK) {
        saved.rule.mode = (walk_mode_t)mode;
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
    if (nvs_get_u8(nvs, "auto_photo", &photo) == ESP_OK) {
        saved.auto_photo = photo != 0;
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
    uint32_t threshold_udb = (uint32_t)llround(settings->rule.threshold_db * 1e6);
    err = nvs_set_u32(nvs, "threshold_udb", threshold_udb);
    if (err == ESP_OK) {
        err = nvs_set_u32(nvs, CSI_THRESHOLD_KEY, (uint32_t)llround(settings->rule.csi_threshold * 1e6));
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "mode", (uint8_t)settings->rule.mode);
    }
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
        err = nvs_set_u8(nvs, "auto_photo", settings->auto_photo);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}
