#include "monitor.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "json.h"
#include "lwip/ip_addr.h"
#include "outputs.h"
#include "photos.h"
#include "ping/ping_sock.h"
#include "rom/ets_sys.h"
#include "sdkconfig.h"
#include "walk_core.h"
#include "wifi.h"

static const char *TAG = "monitor";

#define PING_HZ 100
#define QUEUE_LENGTH 128  /* over a second of packets, about 22 KB with their CSI */
#define HISTORY_WINDOWS 60  /* two minutes */
#define HISTORY_EVENTS 30
#define SENSING_TIMEOUT_US 5000000
#define VALID_EPOCH 1700000000

typedef struct {
    walk_packet_t packet;
    int64_t uptime_us;
} queued_packet_t;

typedef struct {
    uint32_t seq;
    walk_event_type_t type;
    int64_t uptime_ms;
    time_t wall;
    int64_t device_us;
    double score_db;
    double csi_score;
    int64_t duration_us;
} event_record_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;
static esp_ping_handle_t s_ping;
static bool s_csi_enabled;
static volatile bool s_usb_csi;
static volatile uint32_t s_dropped;

/* Guarded by s_lock. */
static walk_settings_t s_settings;
static walk_detector_t s_detector;
static walk_events_t s_events;
static walk_window_t s_windows[HISTORY_WINDOWS];  /* only the aligned ones, which do not overlap */
static bool s_hits[HISTORY_WINDOWS];  /* whether any window that ended during this one was walking */
static int s_window_count;
static bool s_hit;
static bool s_has_live;
static walk_window_t s_live;  /* the last one that ended, overlapping or not */
static event_record_t s_event_log[HISTORY_EVENTS];
static int s_event_count;
static uint32_t s_event_seq;
static int64_t s_last_packet_uptime_us = -1;
static int64_t s_last_device_us;
static int s_last_rssi;
static int s_packets_per_s;
static photo_plan_t s_photo_plan;
static walk_activity_t s_activity;

/* ---- CSI from the Wi-Fi task ---- */

static void print_csi(const wifi_csi_info_t *info, int count)
{
    const wifi_pkt_rx_ctrl_t *rx = &info->rx_ctrl;
    if (!count) {
        ets_printf("type,id,mac,rssi,rate,sig_mode,mcs,bandwidth,smoothing,not_sounding,aggregation,stbc,fec_coding,sgi,noise_floor,ampdu_cnt,channel,secondary_channel,local_timestamp,ant,sig_len,rx_format,len,first_word,data\n");
    }
    ets_printf("CSI_DATA,%d," MACSTR ",%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
               count, MAC2STR(info->mac), rx->rssi, rx->rate, rx->sig_mode,
               rx->mcs, rx->cwb, rx->smoothing, rx->not_sounding,
               rx->aggregation, rx->stbc, rx->fec_coding, rx->sgi,
               rx->noise_floor, rx->ampdu_cnt, rx->channel, rx->secondary_channel,
               rx->timestamp, rx->ant, rx->sig_len, rx->sig_mode);
    ets_printf(",%d,%d,\"[%d", info->len, info->first_word_invalid, info->buf[0]);
    for (int i = 1; i < info->len; i++) {
        ets_printf(",%d", info->buf[i]);
    }
    ets_printf("]\"\n");
}

static void on_csi(void *ctx, wifi_csi_info_t *info)
{
    static int s_count;
    if (!info || !info->buf || memcmp(info->mac, ctx, 6)) {
        return;
    }
    if (s_usb_csi) {
        print_csi(info, s_count);
    }
    const wifi_pkt_rx_ctrl_t *rx = &info->rx_ctrl;
    queued_packet_t item = {
        .packet = {
            .id = s_count,
            .timestamp = rx->timestamp,
            .rssi = rx->rssi,
            .format = {.channel = rx->channel, .secondary_channel = rx->secondary_channel,
                       .sig_mode = rx->sig_mode, .bandwidth = rx->cwb, .len = info->len},
        },
        .uptime_us = esp_timer_get_time(),
    };
    memcpy(item.packet.csi, info->buf, info->len < WALK_CSI_VALUES ? info->len : WALK_CSI_VALUES);
    if (xQueueSend(s_queue, &item, 0) != pdTRUE) {
        s_dropped++;
    }
    s_count++;
}

/* ---- clock ---- */

time_t monitor_wall_time(void)
{
    time_t now = time(NULL);
    return now > VALID_EPOCH ? now : 0;
}

bool monitor_offer_time(time_t now)
{
    if (monitor_wall_time() || now <= VALID_EPOCH) {
        return false;
    }
    struct timeval clock = {.tv_sec = now};
    settimeofday(&clock, NULL);
    ESP_LOGI(TAG, "clock set from a browser");
    return true;
}

static void on_ntp(struct timeval *now)
{
    (void)now;
    ESP_LOGI(TAG, "clock set from NTP");
}

/* ---- detection task ---- */

static void on_event(void *ctx, const walk_event_t *event)
{
    (void)ctx;
    event_record_t record = {
        .seq = ++s_event_seq,
        .type = event->type,
        .uptime_ms = esp_timer_get_time() / 1000,
        .wall = monitor_wall_time(),
        .device_us = event->time_us,
        .score_db = event->score_db,
        .csi_score = event->csi_score,
        .duration_us = event->duration_us,
    };
    s_event_log[s_event_count % HISTORY_EVENTS] = record;
    s_event_count++;
    if (event->type == WALK_EVENT_STARTED) {
        walk_activity_start(&s_activity, record.uptime_ms / 1000);
    }
    ESP_LOGI(TAG, "event %" PRIu32 " %s at %.1f s", record.seq, walk_event_name(event->type),
             event->time_us / 1e6);
}

static void on_window(void *ctx, const walk_window_t *window)
{
    (void)ctx;
    s_live = *window;
    s_has_live = true;
    s_hit |= window->walking;
    if (walk_window_aligned(window)) {
        s_windows[s_window_count % HISTORY_WINDOWS] = *window;
        s_hits[s_window_count % HISTORY_WINDOWS] = s_hit;
        s_window_count++;
        s_hit = false;
    }
    walk_events_window(&s_events, window, on_event, NULL);
    walk_activity_add(&s_activity, esp_timer_get_time() / 1000000, s_events.state);
}

/* Shows over USB how close the board comes to running out of memory. */
static void log_heap(int64_t now)
{
    static int64_t s_next = 30000000;
    if (now >= s_next) {
        s_next = now + 60000000;
        ESP_LOGI(TAG, "heap free %u, low %u, task stack %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
}

static void detection_task(void *arg)
{
    (void)arg;
    int packets = 0;
    int64_t rate_start = esp_timer_get_time();
    bool log_now = false;
    for (;;) {
        queued_packet_t item;
        /* 50 ms keeps the LED blinks on time when no packets arrive. */
        bool received = xQueueReceive(s_queue, &item, pdMS_TO_TICKS(50)) == pdTRUE;
        int64_t now = esp_timer_get_time();

        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (received) {
            packets++;
            walk_detector_push(&s_detector, &item.packet, on_window, NULL);
            s_last_packet_uptime_us = item.uptime_us;
            s_last_device_us = (int64_t)s_detector.clock.elapsed_us;
            s_last_rssi = item.packet.rssi;
        }
        if (s_last_packet_uptime_us >= 0 && now - s_last_packet_uptime_us > SENSING_TIMEOUT_US) {
            walk_events_lost(&s_events, s_last_device_us + (now - s_last_packet_uptime_us),
                             on_event, NULL);
        }
        if (now - rate_start >= 1000000) {
            s_packets_per_s = packets;
            packets = 0;
            rate_start = now;
            log_now = true;
        }
        outputs_show(s_events.state, wifi_connected(), s_settings.trigger_enabled);
        if (photo_plan_due(&s_photo_plan, s_events.state == WALK_STATE_WALKING && s_settings.auto_photo, now)) {
            photos_request_walk();
        }
        xSemaphoreGive(s_lock);
        if (log_now) {
            log_now = false;
            log_heap(now);
        }
    }
}

void monitor_start(const walk_settings_t *settings)
{
    s_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(QUEUE_LENGTH, sizeof(queued_packet_t));
    s_settings = *settings;
    s_usb_csi = settings->usb_csi;
    walk_detector_init(&s_detector, settings->rule);
    walk_events_init(&s_events, settings->quiet_windows * WALK_HOPS,
                     WALK_DEFAULT_MISSING_WINDOWS * WALK_HOPS);
    walk_activity_init(&s_activity);
    xTaskCreate(detection_task, "walk_detect", 4096, NULL, 5, NULL);
}

void monitor_apply_settings(const walk_settings_t *settings)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_settings = *settings;
    s_usb_csi = settings->usb_csi;
    s_detector.windows.rule = settings->rule;
    s_events.quiet_windows = settings->quiet_windows * WALK_HOPS;
    outputs_show(s_events.state, wifi_connected(), s_settings.trigger_enabled);
    xSemaphoreGive(s_lock);
}

void monitor_get_settings(walk_settings_t *settings)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *settings = s_settings;
    xSemaphoreGive(s_lock);
}

void monitor_photo_info(photo_info_t *info)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    info->time = monitor_wall_time();
    info->uptime_ms = esp_timer_get_time() / 1000;
    info->state = (uint8_t)s_events.state;
    info->mode = (uint8_t)s_settings.rule.mode;
    info->threshold_db = (float)s_settings.rule.threshold_db;
    info->csi_threshold = (float)s_settings.rule.csi_threshold;
    info->rssi = (int8_t)s_last_rssi;
    info->packets_per_s = (uint16_t)s_packets_per_s;
    info->has_window = s_has_live && s_live.complete;
    if (info->has_window) {
        info->score_db = (float)s_live.score_db;
        info->csi_score = (float)s_live.csi_score;
        info->walking = s_live.walking;
    }
    xSemaphoreGive(s_lock);
}

/* ---- network side ---- */

static void enable_csi(void)
{
    wifi_csi_config_t config = {
        .lltf_en = true,
        .htltf_en = false,
        .stbc_htltf2_en = false,
        .ltf_merge_en = true,
        .channel_filter_en = true,
        .manu_scale = true,
        .shift = true,
    };
    ESP_ERROR_CHECK(esp_wifi_set_csi_config(&config));
    ESP_ERROR_CHECK(esp_wifi_set_csi_rx_cb(on_csi, (void *)wifi_bssid()));
    ESP_ERROR_CHECK(esp_wifi_set_csi(true));
}

static void restart_ping(void)
{
    if (s_ping) {
        esp_ping_stop(s_ping);
        esp_ping_delete_session(s_ping);
        s_ping = NULL;
    }
    esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
    config.count = 0;
    config.interval_ms = 1000 / PING_HZ;
    /* The ping task sends nothing while it waits for a reply. The default of 1 s made every lost
     * reply a 1 s hole in the CSI, enough to spoil a window. */
    config.timeout_ms = 50;
    config.task_stack_size = 3072;
    config.data_size = 1;
    uint32_t gateway;
    wifi_gateway(&gateway);
    config.target_addr.u_addr.ip4.addr = gateway;
    config.target_addr.type = IPADDR_TYPE_V4;
    esp_ping_callbacks_t callbacks = {0};
    if (esp_ping_new_session(&config, &callbacks, &s_ping) == ESP_OK) {
        esp_ping_start(s_ping);
    } else {
        ESP_LOGE(TAG, "cannot start gateway ping");
    }
}

void monitor_on_got_ip(void)
{
    if (!s_csi_enabled) {
        s_csi_enabled = true;
        enable_csi();
        setenv("TZ", CONFIG_WALK_TIMEZONE, 1);
        tzset();
        esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        sntp.sync_cb = on_ntp;
        esp_netif_sntp_init(&sntp);
    }
    restart_ping();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_last_packet_uptime_us < 0) {
        /* Start the no-packet timeout from the first connection. */
        s_last_packet_uptime_us = esp_timer_get_time();
    }
    xSemaphoreGive(s_lock);
}

/* ---- status JSON ---- */

size_t monitor_status_json(char *buffer, size_t size)
{
    json_t json = {.buffer = buffer, .size = size};
    char ip[16];
    wifi_ip(ip, sizeof ip);
    wifi_ap_record_t ap = {0};
    bool connected = wifi_connected() && esp_wifi_sta_get_ap_info(&ap) == ESP_OK;

    json_put(&json, "{\"wifi\":{\"connected\":%s,\"ip\":\"%s\",\"ssid\":", connected ? "true" : "false", ip);
    json_put_string(&json, connected ? (const char *)ap.ssid : "");
    json_put(&json, ",\"ap_rssi\":%d,\"channel\":%d},", connected ? ap.rssi : 0, connected ? ap.primary : 0);
    json_put(&json, "\"hostname\":\"%s\",\"uptime_s\":%" PRId64 ",\"time\":%lld,",
        CONFIG_WALK_HOSTNAME, esp_timer_get_time() / 1000000, (long long)monitor_wall_time());
    json_put(&json, "\"heap\":{\"free\":%u,\"low\":%u},", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    photos_summary_t photos;
    photos_summary(&photos);
    json_put(&json, "\"photos\":{\"camera\":%s,\"count\":%d,\"capacity\":%d,\"latest\":%" PRIu32 "},",
        photos.camera ? "true" : "false", photos.count, photos.capacity, photos.latest);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    json_put(&json, "\"state\":\"%s\",\"trigger\":{\"active\":%s,\"gpio\":%d},",
        walk_state_name(s_events.state), outputs_trigger_active() ? "true" : "false",
        CONFIG_WALK_TRIGGER_GPIO);
    json_put(&json, "\"settings\":{\"mode\":\"%s\",\"threshold_db\":%.6g,\"csi_threshold\":%.6g,"
        "\"quiet_windows\":%d,\"trigger_enabled\":%s,\"usb_csi\":%s,\"auto_photo\":%s},",
        walk_mode_name(s_settings.rule.mode), s_settings.rule.threshold_db,
        s_settings.rule.csi_threshold, s_settings.quiet_windows,
        s_settings.trigger_enabled ? "true" : "false", s_settings.usb_csi ? "true" : "false",
        s_settings.auto_photo ? "true" : "false");
    const walk_format_t *f = &s_detector.format;
    json_put(&json, "\"sensing\":{\"packets_per_s\":%d,\"last_rssi\":%d,\"dropped\":%" PRIu32 ","
        "\"device_s\":%.3f,\"format_locked\":%s,\"format\":[%d,%d,%d,%d,%d]},",
        s_packets_per_s, s_last_rssi, s_dropped, s_last_device_us / 1e6,
        s_detector.locked ? "true" : "false",
        f->channel, f->secondary_channel, f->sig_mode, f->bandwidth, f->len);

    json_put(&json, "\"live\":");
    if (s_has_live && s_live.complete) {
        json_put(&json, "{\"score\":%.4f,\"csi\":%.6f,\"walking\":%s},", s_live.score_db,
            s_live.csi_score, s_live.walking ? "true" : "false");
    } else {
        json_put(&json, "null,");
    }
    json_put(&json, "\"windows\":[");
    int first = s_window_count > HISTORY_WINDOWS ? s_window_count - HISTORY_WINDOWS : 0;
    for (int i = first; i < s_window_count; i++) {
        const walk_window_t *w = &s_windows[i % HISTORY_WINDOWS];
        json_put(&json, "%s{\"t\":%.1f,\"bins\":%d,", i > first ? "," : "", w->start_us / 1e6, w->filled_bins);
        if (w->complete) {
            json_put(&json, "\"score\":%.4f,\"csi\":%.6f,\"steady\":%.6f,\"walking\":%s,\"hit\":%s}", w->score_db,
                w->csi_score, w->csi_steady, w->walking ? "true" : "false", s_hits[i % HISTORY_WINDOWS] ? "true" : "false");
        } else {
            json_put(&json, "\"score\":null,\"csi\":null,\"steady\":null,\"walking\":null}");
        }
    }
    json_put(&json, "],\"events\":[");
    int oldest = s_event_count > HISTORY_EVENTS ? s_event_count - HISTORY_EVENTS : 0;
    for (int i = s_event_count - 1; i >= oldest; i--) {
        const event_record_t *e = &s_event_log[i % HISTORY_EVENTS];
        json_put(&json, "%s{\"seq\":%" PRIu32 ",\"type\":\"%s\",\"uptime_s\":%.1f,\"time\":%lld,"
            "\"device_s\":%.1f,\"score\":%.4f,\"csi\":%.6f,\"duration_s\":%.1f}",
            i < s_event_count - 1 ? "," : "", e->seq, walk_event_name(e->type), e->uptime_ms / 1e3,
            (long long)e->wall, e->device_us / 1e6, e->score_db, e->csi_score,
            e->duration_us / 1e6);
    }
    json_put(&json, "]}");
    xSemaphoreGive(s_lock);
    return json.overflow ? 0 : json.length;
}

/* One JSON array with a value for every bin from first to last. */
static void put_bins(json_t *json, const char *name, int64_t first, int64_t last,
                     int (*value)(const walk_activity_bin_t *bin))
{
    json_put(json, ",\"%s\":[", name);
    for (int64_t bin = first; bin <= last; bin++) {
        const walk_activity_bin_t *found = walk_activity_bin(&s_activity, bin);
        json_put(json, bin > first ? ",%d" : "%d", found ? value(found) : 0);
    }
    json_put(json, "]");
}

static int hops_to_seconds(int hops)
{
    return (int)((int64_t)hops * WALK_WINDOW_US / WALK_HOPS / 1000000);
}

static int bin_walking_s(const walk_activity_bin_t *bin) { return hops_to_seconds(bin->walking_hops); }
static int bin_sensed_s(const walk_activity_bin_t *bin) { return hops_to_seconds(bin->sensed_hops); }
static int bin_starts(const walk_activity_bin_t *bin) { return bin->starts; }

size_t monitor_activity_json(char *buffer, size_t size)
{
    json_t json = {.buffer = buffer, .size = size};
    int64_t uptime_s = esp_timer_get_time() / 1000000;
    int64_t last = uptime_s / WALK_ACTIVITY_BIN_S;
    int64_t first = last < WALK_ACTIVITY_BINS ? 0 : last - WALK_ACTIVITY_BINS + 1;
    json_put(&json, "{\"uptime_s\":%" PRId64 ",\"time\":%lld,\"bin_s\":%d,\"first\":%" PRId64,
             uptime_s, (long long)monitor_wall_time(), WALK_ACTIVITY_BIN_S, first);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    put_bins(&json, "walking_s", first, last, bin_walking_s);
    put_bins(&json, "sensed_s", first, last, bin_sensed_s);
    put_bins(&json, "starts", first, last, bin_starts);
    xSemaphoreGive(s_lock);
    json_put(&json, "}");
    return json.overflow ? 0 : json.length;
}
