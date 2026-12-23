/*
 * Walk detection core: the RSSI and CSI rules of analysis/walk_detection.py, in C.
 *
 * Each complete 2 s window of device time is split into twenty 100 ms bins and
 * gets two scores. RSSI: the last value of each bin is kept, and the score is
 * the mean absolute difference between adjacent bins. CSI: the amplitude of
 * every subcarrier, relative to the whole packet, is averaged over each bin, and
 * the score is how far those averages move: the square root of the variances
 * over the bins, added up over the subcarriers. Up to four bins
 * may be empty; they are left out of both scores. A score at or above its
 * threshold counts, and the mode says which of the two signals walking needs.
 *
 * A window ends every half second, so that walking shows soon after it begins.
 * Every fourth one is aligned: those do not overlap, and are the windows that
 * the Python detector scores.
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
#define WALK_MIN_BINS 16
#define WALK_JUMP_BINS 5
#define WALK_HOPS 4  /* windows that end in the time of one */
#define WALK_HOP_BINS (WALK_BINS / WALK_HOPS)
#define WALK_WARMUP_PACKETS 100
#define WALK_RELOCK_PACKETS 300  /* this many in a row of other formats: the router has changed */
#define WALK_DEFAULT_THRESHOLD_DB 0.4
#define WALK_DEFAULT_CSI_THRESHOLD 0.025  /* provisional, see analysis/walk_detection.py */
#define WALK_DEFAULT_MODE WALK_MODE_BOTH
#define WALK_DEFAULT_QUIET_WINDOWS 3
#define WALK_DEFAULT_MISSING_WINDOWS 3

/* The LLTF part of the CSI buffer, whose first word the hardware may mark invalid. */
#define WALK_CSI_VALUES 128
#define WALK_CSI_SKIP 4
#define WALK_SUBCARRIERS ((WALK_CSI_VALUES - WALK_CSI_SKIP) / 2)

typedef enum {
    WALK_MODE_BOTH,
    WALK_MODE_EITHER,
    WALK_MODE_RSSI,
    WALK_MODE_CSI,  /* saved by number, so new modes go last */
} walk_mode_t;

const char *walk_mode_name(walk_mode_t mode);
/* Returns false, leaving mode unchanged, for an unknown name. */
bool walk_mode_parse(const char *name, walk_mode_t *mode);

typedef struct {
    double threshold_db;
    double csi_threshold;
    walk_mode_t mode;
} walk_rule_t;

/* The I/Q values of one packet that are compared, with their energy. */
typedef struct {
    int8_t values[WALK_CSI_VALUES - WALK_CSI_SKIP];
    int count;
    int32_t energy;
} walk_csi_t;

/* Takes a CSI buffer of len values. Returns false when what is compared carries no energy. */
bool walk_csi_load(walk_csi_t *csi, const int8_t *data, int len);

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
    int8_t csi[WALK_CSI_VALUES];  /* the first format.len values, if there are fewer */
} walk_packet_t;

typedef struct {
    int64_t start_us;
    int filled_bins;
    bool complete;
    double score_db;
    double csi_score;
    bool walking;
    float csi_steady;  /* csi_score without the WALK_JUMP_BINS oddest bins, so that a short jump does
                        * not count. Only for comparison, and only in aligned windows. */
} walk_window_t;

static inline bool walk_window_aligned(const walk_window_t *window)
{
    return window->start_us % WALK_WINDOW_US == 0;
}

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
    walk_rule_t rule;
    bool open;
    int64_t first_bin;  /* where the first window starts, counted from time 0 */
    int64_t bin;        /* being filled; bin n is kept in slot n % WALK_BINS below */
    int rssi[WALK_BINS];
    uint32_t filled;
    int packets[WALK_BINS];
    float amplitudes[WALK_BINS][WALK_SUBCARRIERS];  /* added up over the packets of the bin */
} walk_windows_t;

void walk_windows_init(walk_windows_t *windows, walk_rule_t rule);
/* Reports every window that ended by time_us, including empty ones. */
void walk_windows_push(walk_windows_t *windows, uint64_t time_us, int rssi, const walk_csi_t *csi,
                       walk_window_cb on_window, void *ctx);

typedef struct {
    bool valid;
    uint64_t time_us;
    walk_format_t format;
    int rssi;
    walk_csi_t csi;
} walk_sample_t;

/* Locks the dominant format from the first WALK_WARMUP_PACKETS packets, then
 * scores those packets and every later one of that format. Packets whose CSI
 * carries no energy are left out. Locks again after WALK_RELOCK_PACKETS packets
 * in a row of other formats, for example when the router moved to another channel. */
typedef struct {
    walk_clock_t clock;
    walk_windows_t windows;
    bool locked;
    walk_format_t format;
    int other_format_count;
    int warmup_count;
    walk_sample_t warmup[WALK_WARMUP_PACKETS];
} walk_detector_t;

void walk_detector_init(walk_detector_t *detector, walk_rule_t rule);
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
    double csi_score;
    int64_t duration_us;
} walk_event_t;

typedef void (*walk_event_cb)(void *ctx, const walk_event_t *event);

/* Turns scored windows into walking and sensing events.
 * Walking starts with the first walking window and stops after quiet_windows
 * complete windows that do not count as walking. Incomplete windows count neither way;
 * missing_windows of them in a row mean sensing is lost. Both limits count the windows
 * passed in: WALK_HOPS of them take 2 s when the overlapping ones are included. */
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

/* How much walking there was, in 10 minute bins over the last 24 hours. Bin n covers the
 * uptime from n * WALK_ACTIVITY_BIN_S on. A hop is WALK_WINDOW_US / WALK_HOPS, half a second. */
#define WALK_ACTIVITY_BIN_S 600
#define WALK_ACTIVITY_BINS 144

typedef struct {
    uint16_t walking_hops;
    uint16_t sensed_hops;  /* walking or not, as long as sensing worked */
    uint16_t starts;       /* how often walking began */
} walk_activity_bin_t;

typedef struct {
    bool open;
    int64_t newest;
    walk_activity_bin_t bins[WALK_ACTIVITY_BINS];  /* bin n is kept in slot n % WALK_ACTIVITY_BINS */
} walk_activity_t;

void walk_activity_init(walk_activity_t *activity);
/* Call once for every window that ends, with the state after it. */
void walk_activity_add(walk_activity_t *activity, int64_t uptime_s, walk_state_t state);
void walk_activity_start(walk_activity_t *activity, int64_t uptime_s);
/* NULL for a bin that has not come yet or is over a day old. */
const walk_activity_bin_t *walk_activity_bin(const walk_activity_t *activity, int64_t bin);

#ifdef __cplusplus
}
#endif
