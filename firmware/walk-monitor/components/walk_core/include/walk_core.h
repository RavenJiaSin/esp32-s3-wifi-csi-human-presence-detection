/*
 * Walk detection core: the T07 RSSI method of analysis/walk_detection.py, in C.
 *
 * Each complete 2 s window of device time is split into twenty 100 ms bins.
 * The last RSSI of each bin is kept, and the window score is the mean absolute
 * difference between adjacent bins. A window scores only when all twenty bins
 * have data, and a score at or above the threshold counts as walking.
 *
 * Nothing here depends on ESP-IDF, so the same code runs in the firmware and
 * in the host tests that compare it with the Python detector.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WALK_WINDOW_US 2000000
#define WALK_BIN_US 100000
#define WALK_BINS (WALK_WINDOW_US / WALK_BIN_US)
#define WALK_WARMUP_PACKETS 100
#define WALK_DEFAULT_THRESHOLD_DB 0.4
#define WALK_DEFAULT_QUIET_WINDOWS 3
#define WALK_DEFAULT_MISSING_WINDOWS 2

/* The packet format, as analysis/replay_csi.packet_format defines it. */
typedef struct {
    int channel;
    int secondary_channel;
    int sig_mode;
    int bandwidth;
    int len;
} walk_format_t;

typedef struct {
    int32_t id;
    uint32_t timestamp;
    int rssi;
    walk_format_t format;
} walk_packet_t;

typedef struct {
    int64_t start_us;
    int filled_bins;
    bool complete;
    double score_db;
    bool walking;
} walk_window_t;

typedef void (*walk_window_cb)(void *ctx, const walk_window_t *window);

/* Device time in microseconds since the first packet. */
typedef struct {
    bool has_previous;
    int32_t previous_id;
    uint32_t previous_timestamp;
    uint64_t elapsed_us;
} walk_clock_t;

/* Returns false, without advancing the clock, for a packet whose id does not
 * increase or whose timestamp steps backwards; the next step is measured from it. */
bool walk_clock_time(walk_clock_t *clock, int32_t id, uint32_t timestamp, uint64_t *time_us);

typedef struct {
    double threshold_db;
    bool open;
    int64_t index;
    int rssi[WALK_BINS];
    uint32_t filled;
} walk_windows_t;

void walk_windows_init(walk_windows_t *windows, double threshold_db);
/* Reports every window that ended before time_us, including empty ones. */
void walk_windows_push(walk_windows_t *windows, uint64_t time_us, int rssi,
                       walk_window_cb on_window, void *ctx);

typedef struct {
    bool valid;
    uint64_t time_us;
    walk_format_t format;
    int rssi;
} walk_sample_t;

/* Locks the dominant format from the first WALK_WARMUP_PACKETS packets, then
 * scores those packets and every later one of that format. */
typedef struct {
    walk_clock_t clock;
    walk_windows_t windows;
    bool locked;
    walk_format_t format;
    int warmup_count;
    walk_sample_t warmup[WALK_WARMUP_PACKETS];
} walk_detector_t;

void walk_detector_init(walk_detector_t *detector, double threshold_db);
void walk_detector_push(walk_detector_t *detector, const walk_packet_t *packet,
                        walk_window_cb on_window, void *ctx);

typedef enum {
    WALK_STATE_WAITING,
    WALK_STATE_IDLE,
    WALK_STATE_WALKING,
    WALK_STATE_NO_SENSING,
} walk_state_t;

typedef enum {
    WALK_EVENT_STARTED,
    WALK_EVENT_STOPPED,
    WALK_EVENT_SENSING_LOST,
    WALK_EVENT_SENSING_RESTORED,
} walk_event_type_t;

typedef struct {
    walk_event_type_t type;
    int64_t time_us;
    double score_db;
    int64_t duration_us;
} walk_event_t;

typedef void (*walk_event_cb)(void *ctx, const walk_event_t *event);

/* Turns scored windows into walking and sensing events.
 * Walking starts with the first walking window and stops after quiet_windows
 * complete windows below the threshold. Incomplete windows count neither way;
 * missing_windows of them in a row mean sensing is lost. */
typedef struct {
    int quiet_windows;
    int missing_windows;
    walk_state_t state;
    int quiet_count;
    int missing_count;
    int64_t walk_start_us;
    int64_t walk_end_us;
} walk_events_t;

void walk_events_init(walk_events_t *events, int quiet_windows, int missing_windows);
void walk_events_window(walk_events_t *events, const walk_window_t *window,
                        walk_event_cb on_event, void *ctx);
/* Marks sensing lost at time_us, for example when no packet has arrived for a while. */
void walk_events_lost(walk_events_t *events, int64_t time_us, walk_event_cb on_event, void *ctx);

const char *walk_state_name(walk_state_t state);
const char *walk_event_name(walk_event_type_t type);

typedef enum {
    WALK_LED_OFF,
    WALK_LED_BLUE,
    WALK_LED_WHITE,
    WALK_LED_GREEN,
    WALK_LED_RED,
    WALK_LED_YELLOW,
} walk_led_t;

/* Status LED colour at uptime_us. Blinking means not ready or a fault, steady means working:
 * blue slow blink   joining Wi-Fi, or reconnecting after it dropped
 * white slow blink  Wi-Fi joined, waiting for the first scored window
 * green steady      idle, nobody walking
 * red steady        walking (also while Wi-Fi is down, as the trigger is still high)
 * yellow fast blink Wi-Fi joined but no usable packets (sensing lost)
 * Slow blinks are 0.5 s on, 0.5 s off; the fast blink is 0.2 s on, 0.2 s off. */
walk_led_t walk_led_for(walk_state_t state, bool wifi_connected, int64_t uptime_us);

#ifdef __cplusplus
}
#endif
