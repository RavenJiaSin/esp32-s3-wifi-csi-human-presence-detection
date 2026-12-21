#pragma once

#include <stdbool.h>

#include "esp_err.h"

/* Settings changed from the web page and kept in NVS across restarts. */
typedef struct {
    double threshold_db;
    int quiet_windows;
    bool trigger_enabled;
    bool usb_csi;
} walk_settings_t;

#define SETTINGS_THRESHOLD_MIN 0.05
#define SETTINGS_THRESHOLD_MAX 5.0
#define SETTINGS_QUIET_MIN 1
#define SETTINGS_QUIET_MAX 30

void settings_defaults(walk_settings_t *settings);
/* Loads saved settings, or defaults when none are saved or they are out of range. */
void settings_load(walk_settings_t *settings);
bool settings_valid(const walk_settings_t *settings);
esp_err_t settings_save(const walk_settings_t *settings);
