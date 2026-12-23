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

/* Two subcarriers with normalized amplitudes 0.6 and 0.8. */
static const walk_csi_t STEADY = {.values = {6, 0, 0, 8}, .count = 4, .energy = 100};

/* ---- collectors ---- */

typedef struct {
    int count;
    walk_window_t items[64];
} windows_seen_t;

static void collect_every_window(void *ctx, const walk_window_t *window)
{
    windows_seen_t *seen = ctx;
    if (seen->count < 64) {
        seen->items[seen->count] = *window;
    }
    seen->count++;
}

/* Only the windows that follow one another without overlap, as the Python detector has them. */
static void collect_window(void *ctx, const walk_window_t *window)
{
    if (walk_window_aligned(window)) {
        collect_every_window(ctx, window);
    }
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

static walk_rule_t rule(walk_mode_t mode, double threshold_db)
{
    walk_rule_t r = {.threshold_db = threshold_db, .csi_threshold = 0.025, .mode = mode};
    return r;
}

/* Fills the twenty bins of window `index` with the given RSSI values. */
static void push_window(walk_windows_t *windows, int64_t index, const int *rssi, windows_seen_t *seen)
{
    for (int i = 0; i < WALK_BINS; i++) {
        walk_windows_push(windows, (uint64_t)(index * WALK_WINDOW_US + i * WALK_BIN_US), rssi[i],
                          &STEADY, collect_window, seen);
    }
}

static walk_window_t window_at(int64_t start_s, bool complete, double score)
{
    walk_window_t window = {
        .start_us = start_s * 1000000,
        .filled_bins = complete ? WALK_BINS : 5,
        .complete = complete,
        .score_db = complete ? score : 0.0,
        .csi_score = complete ? 0.005 : 0.0,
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
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    int rssi[WALK_BINS];
    for (int i = 0; i < WALK_BINS; i++) {
        rssi[i] = (i < 8) ? -30 - (i % 2) : -31;  /* 7 one-dB changes */
    }
    push_window(&windows, 0, rssi, &seen);
    CHECK(seen.count == 0);  /* reported only once a later packet ends it */
    walk_windows_push(&windows, WALK_WINDOW_US, -31, &STEADY, collect_window, &seen);
    CHECK(seen.count == 1);
    CHECK(seen.items[0].start_us == 0);
    CHECK(seen.items[0].complete && seen.items[0].filled_bins == WALK_BINS);
    CHECK(seen.items[0].score_db == 7.0 / 19);
    CHECK(!seen.items[0].walking);
}

static void test_score_at_threshold_counts_as_walking(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 8.0 / 19));
    windows_seen_t seen = {0};
    int rssi[WALK_BINS];
    for (int i = 0; i < WALK_BINS; i++) {
        rssi[i] = (i < 9) ? -30 - (i % 2) : -30;  /* 8 one-dB changes */
    }
    push_window(&windows, 0, rssi, &seen);
    walk_windows_push(&windows, WALK_WINDOW_US, -30, &STEADY, collect_window, &seen);
    CHECK(seen.count == 1 && seen.items[0].walking);
}

static void test_last_rssi_in_a_bin_wins(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    int rssi[WALK_BINS];
    for (int i = 0; i < WALK_BINS; i++) {
        rssi[i] = -40;
    }
    walk_windows_push(&windows, 50000, -10, &STEADY, collect_window, &seen);  /* overwritten below */
    push_window(&windows, 0, rssi, &seen);
    walk_windows_push(&windows, WALK_WINDOW_US, -40, &STEADY, collect_window, &seen);
    CHECK(seen.count == 1 && seen.items[0].score_db == 0.0);
}

static void test_incomplete_window_is_not_scored(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    walk_windows_push(&windows, 0, -30, &STEADY, collect_window, &seen);
    walk_windows_push(&windows, 300000, -50, &STEADY, collect_window, &seen);
    walk_windows_push(&windows, WALK_WINDOW_US + 1, -30, &STEADY, collect_window, &seen);
    CHECK(seen.count == 1);
    CHECK(!seen.items[0].complete && seen.items[0].filled_bins == 2 && !seen.items[0].walking);
}

static void test_four_empty_bins_are_tolerated_and_five_are_not(void)
{
    for (int missing = 4; missing <= 5; missing++) {
        walk_windows_t windows;
        walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
        windows_seen_t seen = {0};
        for (int i = 0; i <= WALK_BINS; i++) {
            if (i >= 6 && i < 6 + missing) {
                continue;
            }
            /* 1 dB steps before the gap, a 20 dB jump across it, then steady */
            walk_windows_push(&windows, (uint64_t)i * WALK_BIN_US, i < 6 ? -30 - i % 2 : -50, &STEADY,
                              collect_window, &seen);
        }
        CHECK(seen.count == 1 && seen.items[0].filled_bins == WALK_BINS - missing);
        CHECK(seen.items[0].complete == (missing == 4));
        CHECK(missing == 5 || seen.items[0].score_db == 5.0 / 14);
    }
}

static void test_a_window_ends_every_half_second(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    for (int i = 0; i <= 30; i++) {  /* steady for 2 s, then 1 dB steps */
        walk_windows_push(&windows, (uint64_t)i * WALK_BIN_US, i < 20 ? -30 : -31 + i % 2, &STEADY,
                          collect_every_window, &seen);
    }
    CHECK(seen.count == 3);
    for (int i = 0; i < 3; i++) {
        CHECK(seen.items[i].start_us == i * 500000 && seen.items[i].complete);
        CHECK(seen.items[i].score_db == 5.0 * i / 19);
        CHECK(walk_window_aligned(&seen.items[i]) == (i == 0));
    }
    CHECK(seen.items[2].walking);
}

/* Every overlapping window must equal the first window of a detector started at its beginning. */
static void test_overlapping_windows_equal_separate_ones(void)
{
    enum { BINS = 200 };
    int rssi[BINS];
    walk_csi_t csi[BINS];
    bool present[BINS];
    srand(5);
    for (int i = 0; i < BINS; i++) {
        rssi[i] = -30 - rand() % 4;
        csi[i] = (walk_csi_t){.values = {6, 0, 0, (int8_t)(7 + rand() % 2)}, .count = 4};
        csi[i].energy = 36 + csi[i].values[3] * csi[i].values[3];
        present[i] = i == 0 || rand() % 6;
    }
    present[BINS - 1] = true;
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_BOTH, 0.4));
    windows_seen_t all = {0};
    for (int i = 0; i < BINS; i++) {
        if (present[i]) {
            walk_windows_push(&windows, (uint64_t)i * WALK_BIN_US, rssi[i], &csi[i], collect_every_window, &all);
        }
    }
    CHECK(all.count == (BINS - WALK_BINS - 1) / 5 + 1);
    int scored = 0;
    for (int w = 0; w < all.count && w < 64; w++) {
        walk_windows_t separate;
        walk_windows_init(&separate, rule(WALK_MODE_BOTH, 0.4));
        windows_seen_t one = {0};
        walk_windows_push(&separate, 0, 0, &STEADY, collect_window, &one);
        separate.filled = 0;
        for (int i = 0; i < WALK_BINS; i++) {
            if (present[5 * w + i]) {
                walk_windows_push(&separate, (uint64_t)i * WALK_BIN_US, rssi[5 * w + i], &csi[5 * w + i],
                                  collect_window, &one);
            }
        }
        walk_windows_push(&separate, WALK_WINDOW_US, 0, &STEADY, collect_window, &one);
        CHECK(one.count == 1);
        CHECK(all.items[w].start_us == w * 500000);
        CHECK(all.items[w].filled_bins == one.items[0].filled_bins);
        CHECK(all.items[w].complete == one.items[0].complete);
        CHECK(all.items[w].score_db == one.items[0].score_db);
        CHECK(all.items[w].csi_score == one.items[0].csi_score);
        CHECK(all.items[w].walking == one.items[0].walking);
        scored += all.items[w].complete;
    }
    CHECK(scored > 5 && scored < all.count);
}

static void test_gap_reports_empty_windows(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    walk_windows_push(&windows, 0, -30, &STEADY, collect_window, &seen);
    walk_windows_push(&windows, 3 * WALK_WINDOW_US, -30, &STEADY, collect_window, &seen);
    CHECK(seen.count == 3);
    CHECK(seen.items[1].start_us == 2000000 && seen.items[1].filled_bins == 0);
    CHECK(seen.items[2].start_us == 4000000 && seen.items[2].filled_bins == 0);
}

static void test_first_window_index_follows_first_time(void)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    walk_windows_push(&windows, 5 * WALK_WINDOW_US + 10, -30, &STEADY, collect_window, &seen);
    walk_windows_push(&windows, 6 * WALK_WINDOW_US, -30, &STEADY, collect_window, &seen);
    CHECK(seen.count == 1 && seen.items[0].start_us == 10000000);
}

/* ---- detector ---- */

static walk_packet_t packet(int32_t id, uint32_t timestamp, int rssi, int len)
{
    walk_packet_t p = {.id = id, .timestamp = timestamp, .rssi = rssi,
                       .format = {.channel = 6, .secondary_channel = 0, .sig_mode = 1,
                                  .bandwidth = 0, .len = len}};
    for (int i = 0; i < WALK_CSI_VALUES; i += 2) {
        p.csi[i] = 3;
        p.csi[i + 1] = -4;
    }
    return p;
}

/* Doubles the I/Q pairs from first_pair on; from pair 33, half of the 62 that count. */
static void boost_csi(walk_packet_t *p, int first_pair)
{
    for (int i = 2 * first_pair; i < WALK_CSI_VALUES; i++) {
        p->csi[i] = (int8_t)(2 * p->csi[i]);
    }
}

static bool near(double value, double expected)
{
    return fabs(value - expected) < 1e-6;
}

/* ---- CSI score ---- */

/* The score of one window that alternates between two packets, 100 ms each. */
static double alternating_score(const walk_packet_t *even, const walk_packet_t *odd)
{
    walk_csi_t csi[2];
    CHECK(walk_csi_load(&csi[0], even->csi, even->format.len));
    CHECK(walk_csi_load(&csi[1], odd->csi, odd->format.len));
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_BOTH, 0.4));
    windows_seen_t seen = {0};
    for (int i = 0; i <= WALK_BINS; i++) {
        walk_windows_push(&windows, (uint64_t)i * WALK_BIN_US, -30, &csi[i % 2], collect_window, &seen);
    }
    CHECK(seen.count == 1 && seen.items[0].complete);
    return seen.items[0].csi_score;
}

/* Between a steady and a half boosted packet every subcarrier moves half its difference. */
static double boosted_score(void)
{
    double steady = 1 / sqrt(62), weak = 1 / sqrt(155), strong = 2 / sqrt(155);
    return sqrt(31 * ((steady - weak) * (steady - weak) + (strong - steady) * (strong - steady))) / 2;
}

static void test_csi_score_adds_up_the_change_of_every_subcarrier(void)
{
    walk_packet_t steady = packet(1, 0, -30, 128);
    walk_packet_t changed = steady;
    boost_csi(&changed, 33);
    CHECK(near(alternating_score(&steady, &steady), 0.0));
    CHECK(near(alternating_score(&steady, &changed), boosted_score()));
}

/* One window of STEADY in which bins from `from` up to `to` look different. */
static walk_window_t window_with_change(int from, int to)
{
    const walk_csi_t other = {.values = {8, 0, 0, 6}, .count = 4, .energy = 100};
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_BOTH, 0.4));
    windows_seen_t seen = {0};
    for (int i = 0; i <= WALK_BINS; i++) {
        walk_windows_push(&windows, (uint64_t)i * WALK_BIN_US, -30, i >= from && i < to ? &other : &STEADY,
                          collect_window, &seen);
    }
    CHECK(seen.count == 1 && seen.items[0].complete);
    return seen.items[0];
}

static void test_steady_csi_score_leaves_out_half_a_second(void)
{
    walk_window_t jump = window_with_change(8, 13);
    CHECK(jump.csi_score > 0.1);
    CHECK(near(jump.csi_steady, 0.0));
    walk_window_t lasting = window_with_change(8, 15);
    CHECK(lasting.csi_steady > 0.05 && lasting.csi_steady < lasting.csi_score);
}

static void test_csi_score_ignores_power_phase_and_first_word(void)
{
    walk_packet_t steady = packet(1, 0, -30, 128);
    walk_packet_t louder = steady, rotated = steady, first_word = steady;
    for (int i = 0; i < WALK_CSI_VALUES; i += 2) {
        louder.csi[i] = 6;
        louder.csi[i + 1] = -8;
        rotated.csi[i] = i % 4 ? 4 : -5;
        rotated.csi[i + 1] = i % 4 ? 3 : 0;
    }
    first_word.csi[0] = 99;
    first_word.csi[3] = -99;
    CHECK(near(alternating_score(&steady, &louder), 0.0));
    CHECK(near(alternating_score(&steady, &rotated), 0.0));
    CHECK(near(alternating_score(&steady, &first_word), 0.0));
}

static void test_csi_at_full_scale_does_not_overflow(void)
{
    walk_packet_t steady = packet(1, 0, -30, 128);
    walk_packet_t full = steady;
    memset(full.csi, -128, sizeof full.csi);
    CHECK(near(alternating_score(&steady, &full), 0.0));  /* both flat over the subcarriers */
}

static void test_csi_without_energy_is_unusable(void)
{
    int8_t data[WALK_CSI_VALUES] = {99, 99, 99, 99};
    walk_csi_t csi;
    CHECK(!walk_csi_load(&csi, data, WALK_CSI_VALUES));
    data[4] = 1;
    CHECK(walk_csi_load(&csi, data, WALK_CSI_VALUES));
    CHECK(!walk_csi_load(&csi, data, 4));
}

/* ---- both signals ---- */

static walk_window_t fused_window(walk_rule_t rule_used, bool rssi_moves, bool csi_moves)
{
    walk_windows_t windows;
    walk_windows_init(&windows, rule_used);
    windows_seen_t seen = {0};
    const walk_csi_t other = {.values = {8, 0, 0, 6}, .count = 4, .energy = 100};
    for (int i = 0; i <= WALK_BINS; i++) {
        walk_windows_push(&windows, (uint64_t)i * WALK_BIN_US, rssi_moves ? -30 - i % 2 : -30,
                          csi_moves && i % 2 ? &other : &STEADY, collect_window, &seen);
    }
    CHECK(seen.count == 1 && seen.items[0].complete);
    return seen.items[0];
}

static void test_modes_combine_rssi_and_csi(void)
{
    const struct { walk_mode_t mode; bool rssi, csi, walking; } cases[] = {
        {WALK_MODE_BOTH, true, true, true},     {WALK_MODE_BOTH, true, false, false},
        {WALK_MODE_BOTH, false, true, false},   {WALK_MODE_EITHER, true, false, true},
        {WALK_MODE_EITHER, false, true, true},  {WALK_MODE_EITHER, false, false, false},
        {WALK_MODE_RSSI, true, false, true},    {WALK_MODE_RSSI, false, true, false},
        {WALK_MODE_CSI, false, true, true},     {WALK_MODE_CSI, true, false, false},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        CHECK(fused_window(rule(cases[i].mode, 0.4), cases[i].rssi, cases[i].csi).walking == cases[i].walking);
    }
    walk_rule_t at_threshold = rule(WALK_MODE_BOTH, 0.4);
    at_threshold.csi_threshold = fused_window(at_threshold, true, true).csi_score;
    CHECK(fused_window(at_threshold, true, true).walking);
}

static void test_csi_score_averages_each_bin_first(void)
{
    /* Two packets that differ share every bin, so the bins are alike; then every other bin
     * holds only the first of them, which is half their difference away from the rest. */
    const walk_csi_t other = {.values = {8, 0, 0, 6}, .count = 4, .energy = 100};
    walk_windows_t windows;
    walk_windows_init(&windows, rule(WALK_MODE_BOTH, 0.4));
    windows_seen_t seen = {0};
    for (int i = 0; i <= 2 * WALK_BINS; i++) {
        uint64_t t = (uint64_t)i * WALK_BIN_US;
        walk_windows_push(&windows, t, -30, &STEADY, collect_window, &seen);
        if (i < WALK_BINS || i % 2) {
            walk_windows_push(&windows, t + 1, -30, &other, collect_window, &seen);
        }
    }
    CHECK(seen.count == 2);
    CHECK(near(seen.items[0].csi_score, 0.0));
    CHECK(near(seen.items[1].csi_score, sqrt(2 * 0.05 * 0.05)));
}

static void test_mode_names_round_trip_and_unknown_is_rejected(void)
{
    walk_mode_t modes[] = {WALK_MODE_BOTH, WALK_MODE_EITHER, WALK_MODE_RSSI, WALK_MODE_CSI};
    const char *names[] = {"both", "either", "rssi", "csi"};
    for (int i = 0; i < 4; i++) {
        walk_mode_t parsed;
        CHECK(strcmp(walk_mode_name(modes[i]), names[i]) == 0);
        CHECK(walk_mode_parse(names[i], &parsed) && parsed == modes[i]);
    }
    walk_mode_t unchanged = WALK_MODE_RSSI;
    CHECK(!walk_mode_parse("csi+rssi", &unchanged) && unchanged == WALK_MODE_RSSI);
}

static void test_detector_needs_changing_csi_as_well_as_rssi(void)
{
    for (int csi_changes = 0; csi_changes < 2; csi_changes++) {
        walk_detector_t *detector = malloc(sizeof *detector);
        walk_detector_init(detector, rule(WALK_MODE_BOTH, 0.4));
        windows_seen_t seen = {0};
        for (int i = 0; i < WALK_WARMUP_PACKETS + 1; i++) {
            walk_packet_t p = packet(i, (uint32_t)i * WALK_BIN_US, -30 - i % 2, 128);
            if (csi_changes && i % 2) {
                boost_csi(&p, 33);
            }
            walk_detector_push(detector, &p, collect_window, &seen);
        }
        CHECK(seen.count == 5);
        CHECK(seen.items[0].score_db == 1.0 && near(seen.items[0].csi_score, csi_changes ? boosted_score() : 0.0));
        CHECK(seen.items[4].walking == (csi_changes == 1));
        free(detector);
    }
}

static void test_detector_locks_dominant_format_after_warmup_and_replays_it(void)
{
    walk_detector_t *detector = malloc(sizeof *detector);
    walk_detector_init(detector, rule(WALK_MODE_BOTH, 0.4));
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
    walk_detector_init(detector, rule(WALK_MODE_BOTH, 0.4));
    for (int i = 0; i < WALK_WARMUP_PACKETS; i++) {
        walk_packet_t p = packet(i, (uint32_t)i * 1000, -30, (i % 2) ? 128 : 384);
        walk_detector_push(detector, &p, NULL, NULL);
    }
    CHECK(detector->locked && detector->format.len == 384);
    free(detector);
}

static void test_detector_locks_again_when_its_format_disappears(void)
{
    walk_detector_t *detector = malloc(sizeof *detector);
    walk_detector_init(detector, rule(WALK_MODE_RSSI, 0.4));
    windows_seen_t seen = {0};
    int32_t id = 0;
    for (; id < 200; id++) {
        walk_packet_t p = packet(id, (uint32_t)id * 10000, -30, 128);
        walk_detector_push(detector, &p, collect_window, &seen);
    }
    /* The router moves to another channel; one stray old packet starts the count again. */
    for (; id < 200 + 2 * WALK_RELOCK_PACKETS; id++) {
        walk_packet_t p = packet(id, (uint32_t)id * 10000, -30, 128);
        p.format.channel = id == 300 ? 6 : 11;
        walk_detector_push(detector, &p, collect_window, &seen);
        if (id == 300 + WALK_RELOCK_PACKETS - 1) {
            CHECK(detector->locked && detector->format.channel == 6);
        }
    }
    CHECK(detector->locked && detector->format.channel == 11);
    for (; id < 1300; id++) {
        walk_packet_t p = packet(id, (uint32_t)id * 10000, -30, 128);
        p.format.channel = 11;
        walk_detector_push(detector, &p, collect_window, &seen);
    }
    CHECK(seen.count > 1 && seen.items[seen.count - 1].complete);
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
    CHECK(seen.items[0].csi_score == 0.005);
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

/* ---- activity over the last day ---- */

static void test_activity_adds_up_time_and_starts_in_ten_minute_bins(void)
{
    static walk_activity_t activity;
    walk_activity_init(&activity);
    CHECK(walk_activity_bin(&activity, 0) == NULL);
    for (int i = 0; i < 6; i++) {
        walk_activity_add(&activity, 100 + i / 2, i < 4 ? WALK_STATE_WALKING : WALK_STATE_IDLE);
    }
    walk_activity_start(&activity, 100);
    walk_activity_add(&activity, 103, WALK_STATE_NO_SENSING);
    walk_activity_add(&activity, 103, WALK_STATE_WAITING);
    walk_activity_add(&activity, WALK_ACTIVITY_BIN_S, WALK_STATE_IDLE);
    const walk_activity_bin_t *first = walk_activity_bin(&activity, 0);
    CHECK(first && first->walking_hops == 4 && first->sensed_hops == 6 && first->starts == 1);
    const walk_activity_bin_t *second = walk_activity_bin(&activity, 1);
    CHECK(second && second->walking_hops == 0 && second->sensed_hops == 1 && second->starts == 0);
    CHECK(walk_activity_bin(&activity, 2) == NULL);
}

static void test_activity_forgets_what_is_older_than_a_day(void)
{
    static walk_activity_t activity;
    walk_activity_init(&activity);
    for (int bin = 0; bin < WALK_ACTIVITY_BINS + 1; bin++) {
        if (bin != 5) {
            walk_activity_add(&activity, (int64_t)bin * WALK_ACTIVITY_BIN_S, WALK_STATE_WALKING);
        }
    }
    CHECK(walk_activity_bin(&activity, 0) == NULL);  /* its place went to the newest */
    CHECK(walk_activity_bin(&activity, 1)->walking_hops == 1);
    CHECK(walk_activity_bin(&activity, 5)->sensed_hops == 0);
    CHECK(walk_activity_bin(&activity, WALK_ACTIVITY_BINS)->walking_hops == 1);
    walk_activity_add(&activity, 1000LL * WALK_ACTIVITY_BIN_S, WALK_STATE_IDLE);
    for (int64_t bin = 1001 - WALK_ACTIVITY_BINS; bin < 1000; bin++) {
        CHECK(walk_activity_bin(&activity, bin)->sensed_hops == 0);
    }
    CHECK(walk_activity_bin(&activity, 1000)->sensed_hops == 1);
}

static void test_a_full_activity_bin_does_not_overflow(void)
{
    static walk_activity_t activity;
    walk_activity_init(&activity);
    for (int i = 0; i < 70000; i++) {
        walk_activity_add(&activity, 1, WALK_STATE_WALKING);
        walk_activity_start(&activity, 1);
    }
    const walk_activity_bin_t *bin = walk_activity_bin(&activity, 0);
    CHECK(bin->walking_hops == UINT16_MAX && bin->sensed_hops == UINT16_MAX && bin->starts == UINT16_MAX);
}

int main(void)
{
    test_steady_csi_score_leaves_out_half_a_second();
    test_activity_adds_up_time_and_starts_in_ten_minute_bins();
    test_activity_forgets_what_is_older_than_a_day();
    test_a_full_activity_bin_does_not_overflow();
    test_clock_starts_at_zero_and_advances_by_timestamp_delta();
    test_clock_handles_timestamp_wraparound();
    test_clock_rejects_repeated_id_and_measures_next_step_from_it();
    test_clock_rejects_backward_timestamp();
    test_full_window_scores_mean_adjacent_difference();
    test_score_at_threshold_counts_as_walking();
    test_last_rssi_in_a_bin_wins();
    test_incomplete_window_is_not_scored();
    test_four_empty_bins_are_tolerated_and_five_are_not();
    test_a_window_ends_every_half_second();
    test_overlapping_windows_equal_separate_ones();
    test_gap_reports_empty_windows();
    test_first_window_index_follows_first_time();
    test_detector_locks_dominant_format_after_warmup_and_replays_it();
    test_detector_tie_goes_to_first_seen_format();
    test_detector_locks_again_when_its_format_disappears();
    test_csi_score_adds_up_the_change_of_every_subcarrier();
    test_csi_score_ignores_power_phase_and_first_word();
    test_csi_at_full_scale_does_not_overflow();
    test_csi_without_energy_is_unusable();
    test_modes_combine_rssi_and_csi();
    test_csi_score_averages_each_bin_first();
    test_mode_names_round_trip_and_unknown_is_rejected();
    test_detector_needs_changing_csi_as_well_as_rssi();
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
