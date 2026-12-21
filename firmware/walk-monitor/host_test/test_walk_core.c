/* Host tests for walk_core. Build and run through tests/test_walk_core.py. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "walk_core.h"

static int failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);         \
            failures++;                                                         \
        }                                                                       \
    } while (0)

/* ---- collectors ---- */

typedef struct {
    int count;
    walk_window_t items[64];
} windows_seen_t;

static void collect_window(void *ctx, const walk_window_t *window)
{
    windows_seen_t *seen = ctx;
    if (seen->count < 64) {
        seen->items[seen->count] = *window;
    }
    seen->count++;
}

typedef struct {
    int count;
    walk_event_t items[64];
} events_seen_t;

static void collect_event(void *ctx, const walk_event_t *event)
{
    events_seen_t *seen = ctx;
    if (seen->count < 64) {
        seen->items[seen->count] = *event;
    }
    seen->count++;
}

/* Fills the twenty bins of window `index` with the given RSSI values. */
static void push_window(walk_windows_t *windows, int64_t index, const int *rssi, windows_seen_t *seen)
{
    for (int i = 0; i < WALK_BINS; i++) {
        walk_windows_push(windows, (uint64_t)(index * WALK_WINDOW_US + i * WALK_BIN_US), rssi[i],
                          collect_window, seen);
    }
}

static walk_window_t window_at(int64_t start_s, bool complete, double score)
{
    walk_window_t window = {
        .start_us = start_s * 1000000,
        .filled_bins = complete ? WALK_BINS : 5,
        .complete = complete,
        .score_db = complete ? score : 0.0,
        .walking = complete && score >= WALK_DEFAULT_THRESHOLD_DB,
    };
    return window;
}

/* ---- clock ---- */

static void test_clock_starts_at_zero_and_advances_by_timestamp_delta(void)
{
    walk_clock_t clock = {0};
    uint64_t t = 99;
    CHECK(walk_clock_time(&clock, 5, 1000, &t) && t == 0);
    CHECK(walk_clock_time(&clock, 6, 1250, &t) && t == 250);
    CHECK(walk_clock_time(&clock, 9, 2250, &t) && t == 1250);
}

static void test_clock_handles_timestamp_wraparound(void)
{
    walk_clock_t clock = {0};
    uint64_t t;
    CHECK(walk_clock_time(&clock, 1, 0xFFFFFF00u, &t) && t == 0);
    CHECK(walk_clock_time(&clock, 2, 0x100u, &t) && t == 0x200);
}

static void test_clock_rejects_repeated_id_and_measures_next_step_from_it(void)
{
    walk_clock_t clock = {0};
    uint64_t t;
    CHECK(walk_clock_time(&clock, 1, 1000, &t));
    CHECK(!walk_clock_time(&clock, 1, 1500, &t));
    CHECK(walk_clock_time(&clock, 2, 1600, &t) && t == 100);
}

static void test_clock_rejects_backward_timestamp(void)
{
    walk_clock_t clock = {0};
    uint64_t t;
    CHECK(walk_clock_time(&clock, 1, 5000, &t));
    CHECK(!walk_clock_time(&clock, 2, 4000, &t));
    CHECK(walk_clock_time(&clock, 3, 4100, &t) && t == 100);
}

/* ---- windows ---- */

static void test_full_window_scores_mean_adjacent_difference(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, 0.4);
    windows_seen_t seen = {0};
    int rssi[WALK_BINS];
    for (int i = 0; i < WALK_BINS; i++) {
        rssi[i] = (i < 8) ? -30 - (i % 2) : -31;  /* 7 one-dB changes */
    }
    push_window(&windows, 0, rssi, &seen);
    CHECK(seen.count == 0);  /* reported only once a later packet ends it */
    walk_windows_push(&windows, WALK_WINDOW_US, -31, collect_window, &seen);
    CHECK(seen.count == 1);
    CHECK(seen.items[0].start_us == 0);
    CHECK(seen.items[0].complete && seen.items[0].filled_bins == WALK_BINS);
    CHECK(seen.items[0].score_db == 7.0 / 19);
    CHECK(!seen.items[0].walking);
}

static void test_score_at_threshold_counts_as_walking(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, 8.0 / 19);
    windows_seen_t seen = {0};
    int rssi[WALK_BINS];
    for (int i = 0; i < WALK_BINS; i++) {
        rssi[i] = (i < 9) ? -30 - (i % 2) : -30;  /* 8 one-dB changes */
    }
    push_window(&windows, 0, rssi, &seen);
    walk_windows_push(&windows, WALK_WINDOW_US, -30, collect_window, &seen);
    CHECK(seen.count == 1 && seen.items[0].walking);
}

static void test_last_rssi_in_a_bin_wins(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, 0.4);
    windows_seen_t seen = {0};
    int rssi[WALK_BINS];
    for (int i = 0; i < WALK_BINS; i++) {
        rssi[i] = -40;
    }
    walk_windows_push(&windows, 50000, -10, collect_window, &seen);  /* overwritten below */
    push_window(&windows, 0, rssi, &seen);
    walk_windows_push(&windows, WALK_WINDOW_US, -40, collect_window, &seen);
    CHECK(seen.count == 1 && seen.items[0].score_db == 0.0);
}

static void test_incomplete_window_is_not_scored(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, 0.4);
    windows_seen_t seen = {0};
    walk_windows_push(&windows, 0, -30, collect_window, &seen);
    walk_windows_push(&windows, 300000, -50, collect_window, &seen);
    walk_windows_push(&windows, WALK_WINDOW_US + 1, -30, collect_window, &seen);
    CHECK(seen.count == 1);
    CHECK(!seen.items[0].complete && seen.items[0].filled_bins == 2 && !seen.items[0].walking);
}

static void test_gap_reports_empty_windows(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, 0.4);
    windows_seen_t seen = {0};
    walk_windows_push(&windows, 0, -30, collect_window, &seen);
    walk_windows_push(&windows, 3 * WALK_WINDOW_US, -30, collect_window, &seen);
    CHECK(seen.count == 3);
    CHECK(seen.items[1].start_us == 2000000 && seen.items[1].filled_bins == 0);
    CHECK(seen.items[2].start_us == 4000000 && seen.items[2].filled_bins == 0);
}

static void test_first_window_index_follows_first_time(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, 0.4);
    windows_seen_t seen = {0};
    walk_windows_push(&windows, 5 * WALK_WINDOW_US + 10, -30, collect_window, &seen);
    walk_windows_push(&windows, 6 * WALK_WINDOW_US, -30, collect_window, &seen);
    CHECK(seen.count == 1 && seen.items[0].start_us == 10000000);
}

/* ---- detector ---- */

static walk_packet_t packet(int32_t id, uint32_t timestamp, int rssi, int len)
{
    walk_packet_t p = {.id = id, .timestamp = timestamp, .rssi = rssi,
                       .format = {.channel = 6, .secondary_channel = 0, .sig_mode = 1,
                                  .bandwidth = 0, .len = len}};
    return p;
}

static void test_detector_locks_dominant_format_after_warmup_and_replays_it(void)
{
    walk_detector_t *detector = malloc(sizeof *detector);
    walk_detector_init(detector, 0.4);
    windows_seen_t seen = {0};
    /* 100 ms per packet, 60 of format 128 and 40 of format 384 in warm-up. */
    int32_t id = 0;
    for (int i = 0; i < WALK_WARMUP_PACKETS; i++, id++) {
        int len = (i % 5 < 3) ? 128 : 384;
        int rssi = (len == 384) ? -90 : -30 - (i % 2);
        walk_packet_t p = packet(id, 1000 + (uint32_t)i * WALK_BIN_US, rssi, len);
        walk_detector_push(detector, &p, collect_window, &seen);
    }
    CHECK(detector->locked && detector->format.len == 128);
    walk_packet_t p = packet(id, 1000 + (uint32_t)id * WALK_BIN_US, -30, 128);
    walk_detector_push(detector, &p, collect_window, &seen);
    /* 10 s of warm-up ends four windows; the 384-byte packets are ignored. */
    CHECK(seen.count == 5);
    for (int i = 0; i < seen.count && i < 64; i++) {
        CHECK(seen.items[i].filled_bins == 12);
    }
    free(detector);
}

static void test_detector_tie_goes_to_first_seen_format(void)
{
    walk_detector_t *detector = malloc(sizeof *detector);
    walk_detector_init(detector, 0.4);
    for (int i = 0; i < WALK_WARMUP_PACKETS; i++) {
        walk_packet_t p = packet(i, (uint32_t)i * 1000, -30, (i % 2) ? 128 : 384);
        walk_detector_push(detector, &p, NULL, NULL);
    }
    CHECK(detector->locked && detector->format.len == 384);
    free(detector);
}

/* ---- events ---- */

static void test_first_idle_window_after_boot_sends_no_event(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    CHECK(events.state == WALK_STATE_WAITING);
    walk_window_t w = window_at(0, true, 0.1);
    walk_events_window(&events, &w, collect_event, &seen);
    CHECK(seen.count == 0 && events.state == WALK_STATE_IDLE);
}

static void test_walking_window_starts_walking(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    walk_window_t w = window_at(4, true, 0.6);
    walk_events_window(&events, &w, collect_event, &seen);
    CHECK(seen.count == 1 && seen.items[0].type == WALK_EVENT_STARTED);
    CHECK(seen.items[0].time_us == 6000000 && seen.items[0].score_db == 0.6);
    CHECK(events.state == WALK_STATE_WALKING);
}

static void test_walking_stops_after_quiet_windows_with_duration(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    double scores[] = {0.6, 0.1, 0.7, 0.1, 0.1, 0.1};
    for (int i = 0; i < 6; i++) {
        walk_window_t w = window_at(2 * i, true, scores[i]);
        walk_events_window(&events, &w, collect_event, &seen);
    }
    CHECK(seen.count == 2);
    CHECK(seen.items[1].type == WALK_EVENT_STOPPED);
    CHECK(seen.items[1].time_us == 12000000);
    CHECK(seen.items[1].duration_us == 6000000);  /* 0 s to the end of the 4 s window */
    CHECK(events.state == WALK_STATE_IDLE);
}

static void test_incomplete_windows_neither_extend_nor_stop_walking(void)
{
    walk_events_t events;
    walk_events_init(&events, 2, 2);
    events_seen_t seen = {0};
    walk_window_t ws[] = {window_at(0, true, 0.6), window_at(2, true, 0.1),
                          window_at(4, false, 0), window_at(6, true, 0.1)};
    for (int i = 0; i < 4; i++) {
        walk_events_window(&events, &ws[i], collect_event, &seen);
    }
    CHECK(seen.count == 2 && seen.items[1].type == WALK_EVENT_STOPPED);
    CHECK(seen.items[1].duration_us == 2000000);
}

static void test_missing_windows_lose_sensing_and_stop_walking_first(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    walk_window_t ws[] = {window_at(0, true, 0.6), window_at(2, false, 0), window_at(4, false, 0)};
    for (int i = 0; i < 3; i++) {
        walk_events_window(&events, &ws[i], collect_event, &seen);
    }
    CHECK(seen.count == 3);
    CHECK(seen.items[1].type == WALK_EVENT_STOPPED && seen.items[1].time_us == 6000000);
    CHECK(seen.items[2].type == WALK_EVENT_SENSING_LOST && seen.items[2].time_us == 6000000);
    CHECK(events.state == WALK_STATE_NO_SENSING);
}

static void test_one_missing_window_is_tolerated(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    walk_window_t ws[] = {window_at(0, true, 0.1), window_at(2, false, 0), window_at(4, true, 0.1),
                          window_at(6, false, 0)};
    for (int i = 0; i < 4; i++) {
        walk_events_window(&events, &ws[i], collect_event, &seen);
    }
    CHECK(seen.count == 0 && events.state == WALK_STATE_IDLE);
}

static void test_complete_window_restores_sensing(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    walk_events_lost(&events, 1000, collect_event, &seen);
    walk_window_t w = window_at(10, true, 0.6);
    walk_events_window(&events, &w, collect_event, &seen);
    CHECK(seen.count == 3);
    CHECK(seen.items[0].type == WALK_EVENT_SENSING_LOST && seen.items[0].time_us == 1000);
    CHECK(seen.items[1].type == WALK_EVENT_SENSING_RESTORED && seen.items[1].time_us == 12000000);
    CHECK(seen.items[2].type == WALK_EVENT_STARTED);
}

static void test_lost_is_reported_once(void)
{
    walk_events_t events;
    walk_events_init(&events, 3, 2);
    events_seen_t seen = {0};
    walk_events_lost(&events, 1000, collect_event, &seen);
    walk_events_lost(&events, 2000, collect_event, &seen);
    walk_window_t w = window_at(0, false, 0);
    walk_events_window(&events, &w, collect_event, &seen);
    walk_events_window(&events, &w, collect_event, &seen);
    CHECK(seen.count == 1);
}

static void test_names(void)
{
    CHECK(strcmp(walk_state_name(WALK_STATE_WALKING), "walking") == 0);
    CHECK(strcmp(walk_state_name(WALK_STATE_NO_SENSING), "no_sensing") == 0);
    CHECK(strcmp(walk_event_name(WALK_EVENT_STARTED), "walk_started") == 0);
    CHECK(strcmp(walk_event_name(WALK_EVENT_SENSING_RESTORED), "sensing_restored") == 0);
}

/* ---- status LED ---- */

static void test_led_blinks_blue_while_joining_wifi(void)
{
    CHECK(walk_led_for(WALK_STATE_WAITING, false, 0) == WALK_LED_BLUE);
    CHECK(walk_led_for(WALK_STATE_WAITING, false, 499999) == WALK_LED_BLUE);
    CHECK(walk_led_for(WALK_STATE_WAITING, false, 500000) == WALK_LED_OFF);
    CHECK(walk_led_for(WALK_STATE_WAITING, false, 1000000) == WALK_LED_BLUE);
}

static void test_led_blinks_blue_when_wifi_drops_while_idle_or_without_sensing(void)
{
    CHECK(walk_led_for(WALK_STATE_IDLE, false, 0) == WALK_LED_BLUE);
    CHECK(walk_led_for(WALK_STATE_IDLE, false, 700000) == WALK_LED_OFF);
    CHECK(walk_led_for(WALK_STATE_NO_SENSING, false, 0) == WALK_LED_BLUE);
    CHECK(walk_led_for(WALK_STATE_NO_SENSING, false, 700000) == WALK_LED_OFF);
}

static void test_led_stays_red_while_walking_even_without_wifi(void)
{
    /* The trigger is still high until walking stops, so the LED agrees with it. */
    CHECK(walk_led_for(WALK_STATE_WALKING, false, 0) == WALK_LED_RED);
    CHECK(walk_led_for(WALK_STATE_WALKING, false, 700000) == WALK_LED_RED);
}

static void test_led_blinks_white_while_waiting_for_first_window(void)
{
    CHECK(walk_led_for(WALK_STATE_WAITING, true, 0) == WALK_LED_WHITE);
    CHECK(walk_led_for(WALK_STATE_WAITING, true, 600000) == WALK_LED_OFF);
    CHECK(walk_led_for(WALK_STATE_WAITING, true, 1100000) == WALK_LED_WHITE);
}

static void test_led_is_steady_green_when_idle(void)
{
    for (int64_t t = 0; t < 2000000; t += 50000) {
        CHECK(walk_led_for(WALK_STATE_IDLE, true, t) == WALK_LED_GREEN);
    }
}

static void test_led_is_steady_red_when_walking(void)
{
    for (int64_t t = 0; t < 2000000; t += 50000) {
        CHECK(walk_led_for(WALK_STATE_WALKING, true, t) == WALK_LED_RED);
    }
}

static void test_led_blinks_yellow_fast_without_sensing(void)
{
    CHECK(walk_led_for(WALK_STATE_NO_SENSING, true, 0) == WALK_LED_YELLOW);
    CHECK(walk_led_for(WALK_STATE_NO_SENSING, true, 199999) == WALK_LED_YELLOW);
    CHECK(walk_led_for(WALK_STATE_NO_SENSING, true, 200000) == WALK_LED_OFF);
    CHECK(walk_led_for(WALK_STATE_NO_SENSING, true, 400000) == WALK_LED_YELLOW);
}

int main(void)
{
    test_clock_starts_at_zero_and_advances_by_timestamp_delta();
    test_clock_handles_timestamp_wraparound();
    test_clock_rejects_repeated_id_and_measures_next_step_from_it();
    test_clock_rejects_backward_timestamp();
    test_full_window_scores_mean_adjacent_difference();
    test_score_at_threshold_counts_as_walking();
    test_last_rssi_in_a_bin_wins();
    test_incomplete_window_is_not_scored();
    test_gap_reports_empty_windows();
    test_first_window_index_follows_first_time();
    test_detector_locks_dominant_format_after_warmup_and_replays_it();
    test_detector_tie_goes_to_first_seen_format();
    test_first_idle_window_after_boot_sends_no_event();
    test_walking_window_starts_walking();
    test_walking_stops_after_quiet_windows_with_duration();
    test_incomplete_windows_neither_extend_nor_stop_walking();
    test_missing_windows_lose_sensing_and_stop_walking_first();
    test_one_missing_window_is_tolerated();
    test_complete_window_restores_sensing();
    test_lost_is_reported_once();
    test_names();
    test_led_blinks_blue_while_joining_wifi();
    test_led_blinks_blue_when_wifi_drops_while_idle_or_without_sensing();
    test_led_stays_red_while_walking_even_without_wifi();
    test_led_blinks_white_while_waiting_for_first_window();
    test_led_is_steady_green_when_idle();
    test_led_is_steady_red_when_walking();
    test_led_blinks_yellow_fast_without_sensing();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all walk_core checks passed\n");
    return 0;
}
