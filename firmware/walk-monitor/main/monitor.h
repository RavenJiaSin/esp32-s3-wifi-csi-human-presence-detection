#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "photo_store.h"
#include "settings.h"

/* Router CSI sensing and walk detection on the board.
 *
 * The Wi-Fi task hands each CSI packet from the joined AP to a queue (and, when
 * enabled, prints it to USB in the recorder's CSI_DATA format). A detection
 * task scores 2 s windows with walk_core, turns them into events, drives the
 * outputs and keeps a short history for the web page. */
void monitor_start(const walk_settings_t *settings);
/* Enables CSI and restarts the 100 Hz gateway ping after each (re)connection. */
void monitor_on_got_ip(void);
void monitor_apply_settings(const walk_settings_t *settings);
void monitor_get_settings(walk_settings_t *settings);
/* Unix time, or 0 while the clock is not set. */
time_t monitor_wall_time(void);
/* Sets the clock from a browser when NTP has not; later NTP answers still correct it. */
bool monitor_offer_time(time_t now);
/* Fills in the time, state, latest window and thresholds; leaves the other fields alone. */
void monitor_photo_info(photo_info_t *info);
/* Writes the current status as JSON; returns its length, or 0 if it did not fit. */
size_t monitor_status_json(char *buffer, size_t size);
/* The last 24 hours in 10 minute bins, oldest first, numbered from start-up:
 * seconds of walking, seconds of working sensing, and how often walking began. */
size_t monitor_activity_json(char *buffer, size_t size);
