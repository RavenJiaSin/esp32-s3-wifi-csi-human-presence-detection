#include "walk_core.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HALF_TIMESTAMP_RANGE 0x80000000u

static const char *const MODE_NAMES[] = {
    [WALK_MODE_BOTH] = "both",
    [WALK_MODE_EITHER] = "either",
    [WALK_MODE_RSSI] = "rssi",
    [WALK_MODE_CSI] = "csi",
};
#define MODE_COUNT ((int)(sizeof MODE_NAMES / sizeof MODE_NAMES[0]))

const char *walk_mode_name(walk_mode_t mode)
{
    return (int)mode >= 0 && (int)mode < MODE_COUNT ? MODE_NAMES[mode] : "unknown";
}

bool walk_mode_parse(const char *name, walk_mode_t *mode)
{
    for (int i = 0; i < MODE_COUNT; i++) {
        if (strcmp(name, MODE_NAMES[i]) == 0) {
            *mode = (walk_mode_t)i;
            return true;
        }
    }
    return false;
}

bool walk_csi_load(walk_csi_t *csi, const int8_t *data, int len)
{
    int end = len < WALK_CSI_VALUES ? len : WALK_CSI_VALUES;
    memset(csi, 0, sizeof *csi);
    for (int i = WALK_CSI_SKIP; i < end; i++) {
        csi->values[csi->count++] = data[i];
        csi->energy += data[i] * data[i];
    }
    return csi->energy > 0;
}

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

void walk_windows_init(walk_windows_t *windows, walk_rule_t rule)
{
    memset(windows, 0, sizeof *windows);
    windows->rule = rule;
}

static int popcount(uint32_t bits)
{
    int count = 0;
    for (; bits; bits &= bits - 1) {
        count++;
    }
    return count;
}

/* Average amplitudes of subcarrier k in the bins of the mask used. Goes through the bins in the
 * order of time, so that the rounding does not depend on where the window lies. */
static int bin_averages(const walk_windows_t *windows, int64_t start, uint32_t used, int k,
                        float average[WALK_BINS])
{
    int count = 0;
    for (int64_t bin = start; bin < start + WALK_BINS; bin++) {
        int slot = (int)(bin % WALK_BINS);
        if (used & (1u << slot)) {
            average[count++] = windows->amplitudes[slot][k] / windows->packets[slot];
        }
    }
    return count;
}

/* How far the average amplitudes of the bins move over the window: the variances over the
 * bins, added up over the subcarriers. */
static float amplitude_change(const walk_windows_t *windows, int64_t start, uint32_t used)
{
    float variance = 0;
    for (int k = 0; k < WALK_SUBCARRIERS; k++) {
        float average[WALK_BINS];
        int count = bin_averages(windows, start, used, k, average);
        float sum = 0;
        for (int i = 0; i < count; i++) {
            sum += average[i];
        }
        float mean = sum / count;
        float squares = 0;
        for (int i = 0; i < count; i++) {
            squares += (average[i] - mean) * (average[i] - mean);
        }
        variance += squares / count;
    }
    return sqrtf(variance);
}

static float median(const float *values, int count)
{
    float sorted[WALK_BINS];
    for (int i = 0; i < count; i++) {
        int at = i;
        for (; at > 0 && sorted[at - 1] > values[i]; at--) {
            sorted[at] = sorted[at - 1];
        }
        sorted[at] = values[i];
    }
    return count % 2 ? sorted[count / 2] : (sorted[count / 2 - 1] + sorted[count / 2]) / 2;
}

/* The filled bins without the WALK_JUMP_BINS that lie farthest from the median amplitudes. */
static uint32_t steadiest_bins(const walk_windows_t *windows, int64_t start)
{
    float distance[WALK_BINS] = {0};  /* squared, in the order of time */
    int count = 0;
    for (int k = 0; k < WALK_SUBCARRIERS; k++) {
        float average[WALK_BINS];
        count = bin_averages(windows, start, windows->filled, k, average);
        float middle = median(average, count);
        for (int i = 0; i < count; i++) {
            distance[i] += (average[i] - middle) * (average[i] - middle);
        }
    }
    int slots[WALK_BINS];
    int filled = 0;
    for (int64_t bin = start; bin < start + WALK_BINS; bin++) {
        int slot = (int)(bin % WALK_BINS);
        if (windows->filled & (1u << slot)) {
            slots[filled++] = slot;
        }
    }
    uint32_t used = windows->filled;
    for (int left_out = 0; left_out < WALK_JUMP_BINS; left_out++) {
        int farthest = 0;
        for (int i = 1; i < count; i++) {
            if (distance[i] >= distance[farthest]) {
                farthest = i;
            }
        }
        distance[farthest] = -1;
        used &= ~(1u << slots[farthest]);
    }
    return used;
}

static bool counts_as_walking(const walk_rule_t *rule, double score_db, double csi_score)
{
    bool rssi_over = score_db >= rule->threshold_db;
    bool csi_over = csi_score >= rule->csi_threshold;
    switch (rule->mode) {
    case WALK_MODE_BOTH: return rssi_over && csi_over;
    case WALK_MODE_EITHER: return rssi_over || csi_over;
    case WALK_MODE_CSI: return csi_over;
    case WALK_MODE_RSSI: break;
    }
    return rssi_over;
}

/* Reports the window of the WALK_BINS bins before windows->bin. */
static void report_window(const walk_windows_t *windows, walk_window_cb on_window, void *ctx)
{
    int64_t start = windows->bin - WALK_BINS;
    walk_window_t window = {
        .start_us = start * WALK_BIN_US,
        .filled_bins = popcount(windows->filled),
    };
    if (window.filled_bins >= WALK_MIN_BINS) {
        int sum = 0;
        int pairs = 0;
        for (int64_t bin = start + 1; bin < windows->bin; bin++) {
            int slot = (int)(bin % WALK_BINS);
            int before = (int)((bin - 1) % WALK_BINS);
            if (windows->filled & (1u << slot) && windows->filled & (1u << before)) {
                sum += abs(windows->rssi[slot] - windows->rssi[before]);
                pairs++;
            }
        }
        window.complete = true;
        window.score_db = (double)sum / pairs;  /* at least 11 pairs with 16 bins */
        window.csi_score = amplitude_change(windows, start, windows->filled);
        if (walk_window_aligned(&window)) {
            window.csi_steady = amplitude_change(windows, start, steadiest_bins(windows, start));
        }
        window.walking = counts_as_walking(&windows->rule, window.score_db, window.csi_score);
    }
    if (on_window) {
        on_window(ctx, &window);
    }
}

void walk_windows_push(walk_windows_t *windows, uint64_t time_us, int rssi, const walk_csi_t *csi,
                       walk_window_cb on_window, void *ctx)
{
    int64_t bin = (int64_t)(time_us / WALK_BIN_US);
    if (!windows->open) {
        windows->open = true;
        windows->first_bin = bin - bin % WALK_BINS;
        windows->bin = bin;
    }
    while (windows->bin < bin) {
        windows->bin++;
        if (windows->bin % WALK_HOP_BINS == 0 && windows->bin - WALK_BINS >= windows->first_bin) {
            report_window(windows, on_window, ctx);
        }
        windows->filled &= ~(1u << (windows->bin % WALK_BINS));  /* the oldest one */
    }
    int slot = (int)(bin % WALK_BINS);
    float *amplitudes = windows->amplitudes[slot];
    if (!(windows->filled & (1u << slot))) {
        windows->filled |= 1u << slot;
        windows->packets[slot] = 0;
        memset(amplitudes, 0, sizeof windows->amplitudes[slot]);
    }
    windows->rssi[slot] = rssi;
    windows->packets[slot]++;
    for (int i = 0; i + 1 < csi->count; i += 2) {
        int power = csi->values[i] * csi->values[i] + csi->values[i + 1] * csi->values[i + 1];
        amplitudes[i / 2] += sqrtf((float)power / csi->energy);
    }
}

void walk_detector_init(walk_detector_t *detector, walk_rule_t rule)
{
    memset(detector, 0, sizeof *detector);
    walk_windows_init(&detector->windows, rule);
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
        walk_windows_push(&detector->windows, sample->time_us, sample->rssi, &sample->csi, on_window, ctx);
    }
}

void walk_detector_push(walk_detector_t *detector, const walk_packet_t *packet,
                        walk_window_cb on_window, void *ctx)
{
    walk_sample_t sample = {.format = packet->format, .rssi = packet->rssi};
    sample.valid = walk_clock_time(&detector->clock, packet->id, packet->timestamp, &sample.time_us);
    if (!walk_csi_load(&sample.csi, packet->csi, packet->format.len)) {
        sample.valid = false;
    }
    if (detector->locked) {
        if (!sample.valid || same_format(&sample.format, &detector->format)) {
            detector->other_format_count = 0;
        } else {
            detector->other_format_count++;
        }
        if (detector->other_format_count < WALK_RELOCK_PACKETS) {
            score_sample(detector, &sample, on_window, ctx);
            return;
        }
        detector->locked = false;
        detector->other_format_count = 0;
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

static void emit(walk_event_type_t type, int64_t time_us, const walk_window_t *window,
                 int64_t duration_us, walk_event_cb on_event, void *ctx)
{
    walk_event_t event = {.type = type, .time_us = time_us, .duration_us = duration_us};
    if (window) {
        event.score_db = window->score_db;
        event.csi_score = window->csi_score;
    }
    if (on_event) {
        on_event(ctx, &event);
    }
}

static void stop_walking(walk_events_t *events, int64_t time_us, const walk_window_t *window,
                         walk_event_cb on_event, void *ctx)
{
    emit(WALK_EVENT_STOPPED, time_us, window, events->walk_end_us - events->walk_start_us,
         on_event, ctx);
    events->state = WALK_STATE_IDLE;
}

void walk_events_lost(walk_events_t *events, int64_t time_us, walk_event_cb on_event, void *ctx)
{
    if (events->state == WALK_STATE_NO_SENSING) {
        return;
    }
    if (events->state == WALK_STATE_WALKING) {
        stop_walking(events, time_us, NULL, on_event, ctx);
    }
    events->state = WALK_STATE_NO_SENSING;
    emit(WALK_EVENT_SENSING_LOST, time_us, NULL, 0, on_event, ctx);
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
        emit(WALK_EVENT_SENSING_RESTORED, end_us, window, 0, on_event, ctx);
        events->state = WALK_STATE_IDLE;
    } else if (events->state == WALK_STATE_WAITING) {
        events->state = WALK_STATE_IDLE;
    }

    if (window->walking) {
        if (events->state != WALK_STATE_WALKING) {
            events->state = WALK_STATE_WALKING;
            events->walk_start_us = window->start_us;
            emit(WALK_EVENT_STARTED, end_us, window, 0, on_event, ctx);
        }
        events->walk_end_us = end_us;
        events->quiet_count = 0;
    } else if (events->state == WALK_STATE_WALKING &&
               ++events->quiet_count >= events->quiet_windows) {
        stop_walking(events, end_us, window, on_event, ctx);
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

void walk_activity_init(walk_activity_t *activity)
{
    memset(activity, 0, sizeof *activity);
}

/* The bin of uptime_s, after clearing those that were skipped. The uptime never goes back. */
static walk_activity_bin_t *activity_bin_at(walk_activity_t *activity, int64_t uptime_s)
{
    int64_t bin = uptime_s / WALK_ACTIVITY_BIN_S;
    if (!activity->open || bin - activity->newest >= WALK_ACTIVITY_BINS) {
        memset(activity->bins, 0, sizeof activity->bins);
        activity->open = true;
        activity->newest = bin;
    }
    while (activity->newest < bin) {
        activity->newest++;
        activity->bins[activity->newest % WALK_ACTIVITY_BINS] = (walk_activity_bin_t){0};
    }
    return &activity->bins[bin % WALK_ACTIVITY_BINS];
}

static void count_up(uint16_t *count)
{
    if (*count < UINT16_MAX) {
        ++*count;
    }
}

void walk_activity_add(walk_activity_t *activity, int64_t uptime_s, walk_state_t state)
{
    walk_activity_bin_t *bin = activity_bin_at(activity, uptime_s);
    if (state == WALK_STATE_WALKING) {
        count_up(&bin->walking_hops);
    }
    if (state == WALK_STATE_WALKING || state == WALK_STATE_IDLE) {
        count_up(&bin->sensed_hops);
    }
}

void walk_activity_start(walk_activity_t *activity, int64_t uptime_s)
{
    count_up(&activity_bin_at(activity, uptime_s)->starts);
}

const walk_activity_bin_t *walk_activity_bin(const walk_activity_t *activity, int64_t bin)
{
    if (!activity->open || bin < 0 || bin > activity->newest || activity->newest - bin >= WALK_ACTIVITY_BINS) {
        return NULL;
    }
    return &activity->bins[bin % WALK_ACTIVITY_BINS];
}
