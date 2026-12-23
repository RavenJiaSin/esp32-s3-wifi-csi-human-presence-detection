#include "web.h"

#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "monitor.h"
#include "photos.h"
#include "settings.h"

static const char *TAG = "web";

#define STATUS_BUFFER 12288
#define ACTIVITY_BUFFER 3072
#define FORM_BUFFER 256
#define PHOTO_JSON 512  /* one photo; its largest values take under 400 bytes */
#define PHOTO_PAGE 12
#define PHOTO_PART 1024  /* sent in small parts to spare the heap */

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

static esp_err_t send_status(httpd_req_t *req)
{
    char *buffer = malloc(STATUS_BUFFER);
    if (!buffer) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }
    size_t length = monitor_status_json(buffer, STATUS_BUFFER);
    esp_err_t err;
    if (length) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        err = httpd_resp_send(req, buffer, (ssize_t)length);
    } else {
        err = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "status too large");
    }
    free(buffer);
    return err;
}

static esp_err_t get_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    /* EMBED_TXTFILES adds a terminating NUL that is not part of the page. */
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

static esp_err_t get_status(httpd_req_t *req)
{
    return send_status(req);
}

typedef enum { FIELD_ABSENT, FIELD_VALID, FIELD_INVALID } field_t;

static field_t form_number(const char *form, const char *key, double *value)
{
    char text[24];
    esp_err_t err = httpd_query_key_value(form, key, text, sizeof text);
    if (err == ESP_ERR_NOT_FOUND) {
        return FIELD_ABSENT;
    }
    if (err != ESP_OK) {
        return FIELD_INVALID;
    }
    char *end;
    *value = strtod(text, &end);
    return (end != text && *end == '\0') ? FIELD_VALID : FIELD_INVALID;
}

static field_t form_mode(const char *form, walk_mode_t *mode)
{
    char text[16];
    esp_err_t err = httpd_query_key_value(form, "mode", text, sizeof text);
    if (err == ESP_ERR_NOT_FOUND) {
        return FIELD_ABSENT;
    }
    return err == ESP_OK && walk_mode_parse(text, mode) ? FIELD_VALID : FIELD_INVALID;
}

static bool receive_form(httpd_req_t *req, char form[FORM_BUFFER])
{
    if (req->content_len >= FORM_BUFFER) {
        return false;
    }
    size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, form + received, req->content_len - received);
        if (n <= 0) {
            return false;
        }
        received += (size_t)n;
    }
    form[received] = '\0';
    return true;
}

/* Body: application/x-www-form-urlencoded with any of mode (both, either, rssi, csi), threshold,
 * csi_threshold, quiet, trigger, usb_csi, auto_photo. */
static esp_err_t post_settings(httpd_req_t *req)
{
    char form[FORM_BUFFER];
    if (!receive_form(req, form)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "form too long or incomplete");
    }

    walk_settings_t settings;
    monitor_get_settings(&settings);
    double value;
    field_t field;
    bool invalid = false;
    if ((field = form_number(form, "threshold", &value)) == FIELD_VALID) {
        settings.rule.threshold_db = value;
    }
    invalid |= field == FIELD_INVALID;
    if ((field = form_number(form, "csi_threshold", &value)) == FIELD_VALID) {
        settings.rule.csi_threshold = value;
    }
    invalid |= field == FIELD_INVALID;
    invalid |= form_mode(form, &settings.rule.mode) == FIELD_INVALID;
    if ((field = form_number(form, "quiet", &value)) == FIELD_VALID) {
        invalid |= value != (int)value;
        settings.quiet_windows = (int)value;
    }
    invalid |= field == FIELD_INVALID;
    if ((field = form_number(form, "trigger", &value)) == FIELD_VALID) {
        settings.trigger_enabled = value != 0;
    }
    invalid |= field == FIELD_INVALID;
    if ((field = form_number(form, "usb_csi", &value)) == FIELD_VALID) {
        settings.usb_csi = value != 0;
    }
    invalid |= field == FIELD_INVALID;
    if ((field = form_number(form, "auto_photo", &value)) == FIELD_VALID) {
        settings.auto_photo = value != 0;
    }
    invalid |= field == FIELD_INVALID;
    if (invalid || !settings_valid(&settings)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "setting out of range");
    }
    esp_err_t err = settings_save(&settings);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving settings failed: %s", esp_err_to_name(err));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "cannot save settings");
    }
    monitor_apply_settings(&settings);
    ESP_LOGI(TAG, "settings: mode %s, RSSI %.3f dB, CSI %.4f, quiet %d, trigger %d, usb %d, photos %d",
             walk_mode_name(settings.rule.mode), settings.rule.threshold_db,
             settings.rule.csi_threshold, settings.quiet_windows, settings.trigger_enabled,
             settings.usb_csi, settings.auto_photo);
    return send_status(req);
}

/* ---- photos ---- */

static esp_err_t send_json(httpd_req_t *req, const char *json, size_t length)
{
    if (!length) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "reply too large");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, (ssize_t)length);
}

/* A photo number from a query or form, or 0 when it is missing or not one. */
static uint32_t photo_number(const char *form, const char *key)
{
    double value;
    return form_number(form, key, &value) == FIELD_VALID && value >= 1 && value <= UINT32_MAX ? (uint32_t)value : 0;
}

/* Query: before=<seq> for the page after that photo. */
static esp_err_t get_photos(httpd_req_t *req)
{
    char query[32] = "";
    httpd_req_get_url_query_str(req, query, sizeof query);
    size_t size = PHOTO_PAGE * PHOTO_JSON;
    char *buffer = malloc(size);
    if (!buffer) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }
    esp_err_t err = send_json(req, buffer, photos_list_json(photo_number(query, "before"), PHOTO_PAGE, buffer, size));
    free(buffer);
    return err;
}

static esp_err_t get_activity(httpd_req_t *req)
{
    char *buffer = malloc(ACTIVITY_BUFFER);
    if (!buffer) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }
    esp_err_t err = send_json(req, buffer, monitor_activity_json(buffer, ACTIVITY_BUFFER));
    free(buffer);
    return err;
}

/* Query: seq=<seq>. */
static esp_err_t get_photo(httpd_req_t *req)
{
    char query[48] = "";
    httpd_req_get_url_query_str(req, query, sizeof query);
    uint32_t seq = photo_number(query, "seq");
    size_t length = photos_length(seq);
    if (!length) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no such photo");
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "private, max-age=86400");
    uint8_t part[PHOTO_PART];
    for (size_t offset = 0; offset < length; offset += sizeof part) {
        size_t n = length - offset < sizeof part ? length - offset : sizeof part;
        /* Failing here closes the connection, so the browser sees a broken image, not a mixed one. */
        if (photos_read(seq, offset, part, n) != ESP_OK ||
            httpd_resp_send_chunk(req, (const char *)part, (ssize_t)n) != ESP_OK) {
            return ESP_FAIL;
        }
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* Body: time=<Unix time>. Ignored when the clock is already set. */
static esp_err_t post_time(httpd_req_t *req)
{
    char form[FORM_BUFFER];
    double now;
    if (!receive_form(req, form) || form_number(form, "time", &now) != FIELD_VALID || !(now >= 0 && now < 1e11)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "need time");
    }
    monitor_offer_time((time_t)now);
    return send_json(req, "{}", 2);
}

static esp_err_t post_photo(httpd_req_t *req)
{
    photo_info_t info;
    esp_err_t err = photos_take(&info);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   err == ESP_ERR_NOT_FOUND ? "no camera" :
                                   err == ESP_ERR_TIMEOUT ? "camera timeout" : "cannot save photo");
    }
    char json[PHOTO_JSON];
    return send_json(req, json, photos_info_json(&info, json, sizeof json));
}

/* Body: seq=<seq> for one photo, or all=1. */
static esp_err_t post_delete(httpd_req_t *req)
{
    char form[FORM_BUFFER];
    if (!receive_form(req, form)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "form too long or incomplete");
    }
    uint32_t seq = photo_number(form, "seq");
    double all = 0;
    esp_err_t err = seq ? photos_delete(seq)
                  : form_number(form, "all", &all) == FIELD_VALID && all == 1 ? photos_clear() : ESP_ERR_INVALID_ARG;
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "need seq or all=1");
    }
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {  /* already gone is as good as deleted */
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "cannot delete photo");
    }
    return send_json(req, "{}", 2);
}

void web_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.max_uri_handlers = 12;
    config.lru_purge_enable = true;  /* a gallery opens several connections per browser */
    httpd_handle_t server;
    ESP_ERROR_CHECK(httpd_start(&server, &config));
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = get_index},
        {.uri = "/api/status", .method = HTTP_GET, .handler = get_status},
        {.uri = "/api/activity", .method = HTTP_GET, .handler = get_activity},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = post_settings},
        {.uri = "/api/photos", .method = HTTP_GET, .handler = get_photos},
        {.uri = "/api/photos/take", .method = HTTP_POST, .handler = post_photo},
        {.uri = "/api/photos/delete", .method = HTTP_POST, .handler = post_delete},
        {.uri = "/api/time", .method = HTTP_POST, .handler = post_time},
        {.uri = "/photo", .method = HTTP_GET, .handler = get_photo},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
}
