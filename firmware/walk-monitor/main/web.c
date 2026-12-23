#include "web.h"

#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "monitor.h"
#include "settings.h"

static const char *TAG = "web";

#define STATUS_BUFFER 12288
#define FORM_BUFFER 256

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

/* Body: application/x-www-form-urlencoded with any of mode (both, either, rssi), threshold,
 * csi_threshold, quiet, trigger, usb_csi. */
static esp_err_t post_settings(httpd_req_t *req)
{
    char form[FORM_BUFFER];
    if (req->content_len >= sizeof form) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "form too long");
    }
    size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, form + received, req->content_len - received);
        if (n <= 0) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "incomplete form");
        }
        received += (size_t)n;
    }
    form[received] = '\0';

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
    if (invalid || !settings_valid(&settings)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "setting out of range");
    }
    esp_err_t err = settings_save(&settings);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving settings failed: %s", esp_err_to_name(err));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "cannot save settings");
    }
    monitor_apply_settings(&settings);
    ESP_LOGI(TAG, "settings: mode %s, RSSI %.3f dB, CSI %.4f, quiet %d, trigger %d, usb %d",
             walk_mode_name(settings.rule.mode), settings.rule.threshold_db,
             settings.rule.csi_threshold, settings.quiet_windows, settings.trigger_enabled,
             settings.usb_csi);
    return send_status(req);
}

void web_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    httpd_handle_t server;
    ESP_ERROR_CHECK(httpd_start(&server, &config));
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = get_index},
        {.uri = "/api/status", .method = HTTP_GET, .handler = get_status},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = post_settings},
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
}
