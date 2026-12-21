#include "walk_core.h"

#include <stdlib.h>
#include <string.h>

#define HALF_TIMESTAMP_RANGE 0x80000000u
#define ALL_BINS ((1u << WALK_BINS) - 1u)

bool walk_clock_time(walk_clock_t *clock, int32_t id, uint32_t timestamp, uint64_t *time_us)
{
    bool had_previous = clock->has_previous;
    int32_t previous_id = clock->previous_id;
    uint32_t previous_timestamp = clock->previous_timestamp;
    clock->has_previous = true;
    clock->previous_id = id;
    clock->previous_timestamp = timestamp;
    if (!had_previous) {
        *time_us = 0;
        return true;
    }
    uint32_t delta = timestamp - previous_timestamp;  /* modulo 2^32 */
    if (id <= previous_id || delta >= HALF_TIMESTAMP_RANGE) {
        return false;
    }
    clock->elapsed_us += delta;
    *time_us = clock->elapsed_us;
    return true;
}

void walk_windows_init(walk_windows_t *windows, double threshold_db)
{
    memset(windows, 0, sizeof *windows);
    windows->threshold_db = threshold_db;
}

static int popcount(uint32_t bits)
{
    int count = 0;
    for (; bits; bits &= bits - 1) {
        count++;
    }
    return count;
}

static void close_window(walk_windows_t *windows, walk_window_cb on_window, void *ctx)
{
    walk_window_t window = {
        .start_us = windows->index * WALK_WINDOW_US,
        .filled_bins = popcount(windows->filled),
    };
    if (windows->filled == ALL_BINS) {
        int sum = 0;
        for (int i = 1; i < WALK_BINS; i++) {
            sum += abs(windows->rssi[i] - windows->rssi[i - 1]);
        }
        window.complete = true;
        window.score_db = (double)sum / (WALK_BINS - 1);
        window.walking = window.score_db >= windows->threshold_db;
    }
    windows->filled = 0;
    if (on_window) {
        on_window(ctx, &window);
    }
}

void walk_windows_push(walk_windows_t *windows, uint64_t time_us, int rssi,
                       walk_window_cb on_window, void *ctx)
{
    int64_t index = (int64_t)(time_us / WALK_WINDOW_US);
    if (!windows->open) {
        windows->open = true;
        windows->index = index;
    }
    while (windows->index < index) {
        close_window(windows, on_window, ctx);
        windows->index++;
    }
    int bin = (int)(time_us % WALK_WINDOW_US / WALK_BIN_US);
    windows->rssi[bin] = rssi;
    windows->filled |= 1u << bin;
}

void walk_detector_init(walk_detector_t *detector, double threshold_db)
{
    memset(detector, 0, sizeof *detector);
    walk_windows_init(&detector->windows, threshold_db);
}

static bool same_format(const walk_format_t *a, const walk_format_t *b)
{
    return a->channel == b->channel && a->secondary_channel == b->secondary_channel &&
           a->sig_mode == b->sig_mode && a->bandwidth == b->bandwidth && a->len == b->len;
}

/* The most common format; a tie goes to the one seen first. */
static walk_format_t dominant_format(const walk_sample_t *samples, int count)
{
    int best = 0;
    int best_count = 0;
    for (int i = 0; i < count; i++) {
        bool seen_before = false;
        for (int j = 0; j < i && !seen_before; j++) {
            seen_before = same_format(&samples[j].format, &samples[i].format);
        }
        if (seen_before) {
            continue;
        }
        int n = 0;
        for (int j = i; j < count; j++) {
            n += same_format(&samples[j].format, &samples[i].format);
        }
        if (n > best_count) {
            best = i;
            best_count = n;
        }
    }
    return samples[best].format;
}

static void score_sample(walk_detector_t *detector, const walk_sample_t *sample,
                         walk_window_cb on_window, void *ctx)
{
    if (sample->valid && same_format(&sample->format, &detector->format)) {
        walk_windows_push(&detector->windows, sample->time_us, sample->rssi, on_window, ctx);
    }
}

void walk_detector_push(walk_detector_t *detector, const walk_packet_t *packet,
                        walk_window_cb on_window, void *ctx)
{
    walk_sample_t sample = {.format = packet->format, .rssi = packet->rssi};
    sample.valid = walk_clock_time(&detector->clock, packet->id, packet->timestamp, &sample.time_us);
    if (detector->locked) {
        score_sample(detector, &sample, on_window, ctx);
        return;
    }
    detector->warmup[detector->warmup_count++] = sample;
    if (detector->warmup_count < WALK_WARMUP_PACKETS) {
        return;
    }
    detector->format = dominant_format(detector->warmup, detector->warmup_count);
    detector->locked = true;
    for (int i = 0; i < detector->warmup_count; i++) {
        score_sample(detector, &detector->warmup[i], on_window, ctx);
    }
    detector->warmup_count = 0;
}

void walk_events_init(walk_events_t *events, int quiet_windows, int missing_windows)
{
    memset(events, 0, sizeof *events);
    events->quiet_windows = quiet_windows;
    events->missing_windows = missing_windows;
    events->state = WALK_STATE_WAITING;
}

static void emit(walk_event_type_t type, int64_t time_us, double score_db, int64_t duration_us,
                 walk_event_cb on_event, void *ctx)
{
    walk_event_t event = {.type = type, .time_us = time_us, .score_db = score_db,
                          .duration_us = duration_us};
    if (on_event) {
        on_event(ctx, &event);
    }
}

static void stop_walking(walk_events_t *events, int64_t time_us, double score_db,
                         walk_event_cb on_event, void *ctx)
{
    emit(WALK_EVENT_STOPPED, time_us, score_db, events->walk_end_us - events->walk_start_us,
         on_event, ctx);
    events->state = WALK_STATE_IDLE;
}

void walk_events_lost(walk_events_t *events, int64_t time_us, walk_event_cb on_event, void *ctx)
{
    if (events->state == WALK_STATE_NO_SENSING) {
        return;
    }
    if (events->state == WALK_STATE_WALKING) {
        stop_walking(events, time_us, 0.0, on_event, ctx);
    }
    events->state = WALK_STATE_NO_SENSING;
    emit(WALK_EVENT_SENSING_LOST, time_us, 0.0, 0, on_event, ctx);
}

void walk_events_window(walk_events_t *events, const walk_window_t *window,
                        walk_event_cb on_event, void *ctx)
{
    int64_t end_us = window->start_us + WALK_WINDOW_US;
    if (!window->complete) {
        if (++events->missing_count >= events->missing_windows) {
            walk_events_lost(events, end_us, on_event, ctx);
        }
        return;
    }
    events->missing_count = 0;
    if (events->state == WALK_STATE_NO_SENSING) {
        emit(WALK_EVENT_SENSING_RESTORED, end_us, window->score_db, 0, on_event, ctx);
        events->state = WALK_STATE_IDLE;
    } else if (events->state == WALK_STATE_WAITING) {
        events->state = WALK_STATE_IDLE;
    }

    if (window->walking) {
        if (events->state != WALK_STATE_WALKING) {
            events->state = WALK_STATE_WALKING;
            events->walk_start_us = window->start_us;
            emit(WALK_EVENT_STARTED, end_us, window->score_db, 0, on_event, ctx);
        }
        events->walk_end_us = end_us;
        events->quiet_count = 0;
    } else if (events->state == WALK_STATE_WALKING &&
               ++events->quiet_count >= events->quiet_windows) {
        stop_walking(events, end_us, window->score_db, on_event, ctx);
    }
}

const char *walk_state_name(walk_state_t state)
{
    switch (state) {
    case WALK_STATE_WAITING: return "waiting";
    case WALK_STATE_IDLE: return "idle";
    case WALK_STATE_WALKING: return "walking";
    case WALK_STATE_NO_SENSING: return "no_sensing";
    }
    return "unknown";
}

const char *walk_event_name(walk_event_type_t type)
{
    switch (type) {
    case WALK_EVENT_STARTED: return "walk_started";
    case WALK_EVENT_STOPPED: return "walk_stopped";
    case WALK_EVENT_SENSING_LOST: return "sensing_lost";
    case WALK_EVENT_SENSING_RESTORED: return "sensing_restored";
    }
    return "unknown";
}

static walk_led_t blink(walk_led_t color, int64_t half_period_us, int64_t uptime_us)
{
    return (uptime_us / half_period_us) % 2 == 0 ? color : WALK_LED_OFF;
}

walk_led_t walk_led_for(walk_state_t state, bool wifi_connected, int64_t uptime_us)
{
    const int64_t slow = 500000;
    const int64_t fast = 200000;
    if (state == WALK_STATE_WALKING) {
        return WALK_LED_RED;
    }
    if (!wifi_connected) {
        return blink(WALK_LED_BLUE, slow, uptime_us);
    }
    switch (state) {
    case WALK_STATE_WAITING: return blink(WALK_LED_WHITE, slow, uptime_us);
    case WALK_STATE_IDLE: return WALK_LED_GREEN;
    case WALK_STATE_NO_SENSING: return blink(WALK_LED_YELLOW, fast, uptime_us);
    default: return WALK_LED_RED;
    }
}
