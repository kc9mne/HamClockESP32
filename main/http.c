#include "http.h"

#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "http";

#define MAX_BODY (4 * 1024 * 1024)   // NOAA 1-minute solar-wind files are ~2.7 MB

typedef struct {
    char *buf;
    size_t len, cap;
} body_t;

static esp_err_t on_http(esp_http_client_event_t *evt)
{
    body_t *b = evt->user_data;
    if (evt->event_id != HTTP_EVENT_ON_DATA) {
        return ESP_OK;
    }
    if (b->len + evt->data_len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 8192;
        while (cap < b->len + evt->data_len + 1) {
            cap *= 2;
        }
        if (cap > MAX_BODY) {
            return ESP_FAIL;
        }
        char *nb = heap_caps_realloc(b->buf, cap, MALLOC_CAP_SPIRAM);
        if (!nb) {
            return ESP_ERR_NO_MEM;
        }
        b->buf = nb;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, evt->data, evt->data_len);
    b->len += evt->data_len;
    b->buf[b->len] = '\0';
    return ESP_OK;
}

bool http_get(const char *url, char **body, size_t *len)
{
    int status;
    return http_get_status(url, body, len, &status);
}

bool http_get_status(const char *url, char **body, size_t *len, int *out_status)
{
    body_t b = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_http,
        .user_data = &b,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        // NWS (and others) ask automated clients to identify themselves.
        .user_agent = "ShackClock/1.0 (amateur radio clock)",
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    *out_status = err == ESP_OK ? status : 0;

    if (err == ESP_OK && status == 200 && b.buf) {
        *body = b.buf;
        *len = b.len;
        return true;
    }
    ESP_LOGW(TAG, "%s: %s, HTTP %d, %u bytes", url, esp_err_to_name(err), status, (unsigned)b.len);
    heap_caps_free(b.buf);
    return false;
}
