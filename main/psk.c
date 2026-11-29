#include "psk.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "net.h"
#include "nvs.h"
#include "station.h"
#include "sun.h"

static const char *TAG = "psk";

#define BROKER "mqtt://mqtt.pskreporter.info:1883"


const char *const psk_band_names[PSK_BAND_COUNT] = {
    "160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m", "other",
};
const uint32_t psk_band_colours[PSK_BAND_COUNT] = {
    0xB07A3C, 0xE040FB, 0x9E9E9E, 0x4FC3F7, 0x26C6A6, 0xFF5252,
    0xFFEB3B, 0xFF9800, 0x9CCC65, 0xF06292, 0xFFFFFF, 0xBDBDBD,
};

static psk_spot_t *s_spots;   // PSRAM, PSK_MAX_SPOTS entries
static int s_count;
static uint32_t s_gen;
static volatile bool s_connected;
static SemaphoreHandle_t s_lock;
static double s_home_lat, s_home_lon;
static bool s_home_valid;
static char s_call[16];   // station callsign, upper case as the feed uses
static char s_grid[5];    // first 4 characters of the station grid, upper case
static volatile psk_mode_t s_mode = PSK_MODE_CALL;
static volatile int s_age_s = PSK_DEFAULT_AGE_S;
static esp_mqtt_client_handle_t s_client;

static uint8_t band_index(const char *b)
{
    for (int i = 0; i < PSK_BAND_OTHER; i++) {
        if (strcmp(b, psk_band_names[i]) == 0) {
            return i;
        }
    }
    return PSK_BAND_OTHER;
}

static double distance_km(double lat1, double lon1, double lat2, double lon2)
{
    const double r = M_PI / 180.0;
    double c = sin(lat1 * r) * sin(lat2 * r) + cos(lat1 * r) * cos(lat2 * r) * cos((lon2 - lon1) * r);
    if (c > 1) c = 1;
    if (c < -1) c = -1;
    return 6371.0 * acos(c);
}

static void expire_locked(time_t now)
{
    int w = 0;
    for (int i = 0; i < s_count; i++) {
        if (now - s_spots[i].t < psk_window_s()) {
            s_spots[w++] = s_spots[i];
        }
    }
    if (w != s_count) {
        s_count = w;
        s_gen++;
    }
}

static void add_spot(const psk_spot_t *sp)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    expire_locked(time(NULL));
    // One entry per station, band and direction; a new report just refreshes it.
    int slot = -1;
    for (int i = 0; i < s_count; i++) {
        if (s_spots[i].band == sp->band && s_spots[i].heard_me == sp->heard_me &&
            strcmp(s_spots[i].call, sp->call) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (s_count < PSK_MAX_SPOTS) {
            slot = s_count++;
        } else {
            slot = 0;   // full: replace the oldest
            for (int i = 1; i < s_count; i++) {
                if (s_spots[i].t < s_spots[slot].t) {
                    slot = i;
                }
            }
        }
    }
    s_spots[slot] = *sp;
    s_gen++;

    static time_t last_log;
    if (sp->t - last_log >= 60) {
        last_log = sp->t;
        int tx = 0;
        for (int i = 0; i < s_count; i++) {
            tx += s_spots[i].heard_me;
        }
        ESP_LOGI(TAG, "%d spots in last %d min (%d heard me, %d I heard); latest %s %s %d dB %.0f km",
                 s_count, psk_window_s() / 60, tx, s_count - tx, sp->call, psk_band_names[sp->band], sp->snr, sp->km);
    }
    xSemaphoreGive(s_lock);
}

// True if a locator lies in our 4-character grid square.
static bool in_home_grid(const cJSON *loc)
{
    return cJSON_IsString(loc) && strncasecmp(loc->valuestring, s_grid, 4) == 0;
}

static void handle_message(const char *data, int len)
{
    cJSON *j = cJSON_ParseWithLength(data, len);
    if (!j) {
        return;
    }
    const cJSON *sc = cJSON_GetObjectItem(j, "sc"), *rc = cJSON_GetObjectItem(j, "rc");
    const cJSON *sl = cJSON_GetObjectItem(j, "sl"), *rl = cJSON_GetObjectItem(j, "rl");
    const cJSON *b = cJSON_GetObjectItem(j, "b"), *f = cJSON_GetObjectItem(j, "f");
    const cJSON *rp = cJSON_GetObjectItem(j, "rp");
    if (!cJSON_IsString(sc) || !cJSON_IsString(rc)) {
        cJSON_Delete(j);
        return;
    }

    // Work out which end is "us" for the current mode. This also drops stray messages from
    // the previous mode's subscription that arrive just after a switch.
    psk_spot_t sp = {0};
    if (s_mode == PSK_MODE_GRID) {
        if (in_home_grid(sl)) sp.heard_me = true;          // a station here was heard elsewhere
        else if (in_home_grid(rl)) sp.heard_me = false;    // a station here heard someone
        else { cJSON_Delete(j); return; }
    } else {
        if (strcasecmp(sc->valuestring, s_call) == 0) sp.heard_me = true;
        else if (strcasecmp(rc->valuestring, s_call) == 0) sp.heard_me = false;
        else { cJSON_Delete(j); return; }
    }

    const cJSON *other_call = sp.heard_me ? rc : sc;
    const cJSON *other_loc = sp.heard_me ? rl : sl;
    double lat, lon;
    if (!cJSON_IsString(other_loc) || !maidenhead_to_latlon(other_loc->valuestring, &lat, &lon)) {
        cJSON_Delete(j);   // can't place it on the map
        return;
    }
    strlcpy(sp.call, other_call->valuestring, sizeof(sp.call));
    sp.lat = (float)lat;
    sp.lon = (float)lon;
    sp.km = s_home_valid ? (float)distance_km(s_home_lat, s_home_lon, lat, lon) : 0;
    sp.band = cJSON_IsString(b) ? band_index(b->valuestring) : PSK_BAND_OTHER;
    sp.freq_hz = cJSON_IsNumber(f) ? (uint32_t)f->valuedouble : 0;
    sp.snr = cJSON_IsNumber(rp) ? (int8_t)rp->valueint : 0;
    sp.t = time(NULL);   // our own clock, so expiry is consistent
    cJSON_Delete(j);

    add_spot(&sp);
}

// Topic layout: pskr/filter/v2/{band}/{mode}/{sender}/{receiver}/{s.loc}/{r.loc}/{s.dxcc}/{r.dxcc}
// Locators in topics are the 4-character square.
static void mode_topics(psk_mode_t mode, char tx[96], char rx[96])
{
    if (mode == PSK_MODE_GRID) {
        snprintf(tx, 96, "pskr/filter/v2/+/+/+/+/%s/#", s_grid);
        snprintf(rx, 96, "pskr/filter/v2/+/+/+/+/+/%s/#", s_grid);
    } else {
        snprintf(tx, 96, "pskr/filter/v2/+/+/%s/#", s_call);
        snprintf(rx, 96, "pskr/filter/v2/+/+/+/%s/#", s_call);
    }
}

static void subscribe_mode(psk_mode_t mode)
{
    char tx[96], rx[96];
    mode_topics(mode, tx, rx);
    esp_mqtt_client_subscribe(s_client, tx, 0);
    esp_mqtt_client_subscribe(s_client, rx, 0);
    ESP_LOGI(TAG, "watching %s", mode == PSK_MODE_GRID ? s_grid : s_call);
}

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        subscribe_mode(s_mode);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "disconnected");
        break;
    case MQTT_EVENT_DATA:
        // Spot messages are ~200 bytes, well inside one buffer, so no reassembly is needed.
        if (e->current_data_offset == 0 && e->data_len == e->total_data_len) {
            handle_message(e->data, e->data_len);
        }
        break;
    default:
        break;
    }
}

static void start_when_online(void *arg)
{
    while (net_state() != NET_CONNECTED) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    esp_mqtt_client_start(s_client);
    vTaskDelete(NULL);
}

#define NVS_NS "psk"

// Takes our own copy of the station settings (the station module's strings belong to the UI task).
static void copy_station(void)
{
    strlcpy(s_call, station_call(), sizeof(s_call));
    for (int i = 0; i < 4; i++) {
        s_grid[i] = toupper((unsigned char)station_grid()[i]);
    }
    s_grid[4] = '\0';
    s_home_valid = station_latlon(&s_home_lat, &s_home_lon);
}

void psk_station_changed(void)
{
    if (!s_lock) {
        return;
    }
    char tx[96], rx[96];
    mode_topics(s_mode, tx, rx);     // topics for the old callsign/grid
    xSemaphoreTake(s_lock, portMAX_DELAY);
    copy_station();
    s_count = 0;
    s_gen++;
    xSemaphoreGive(s_lock);
    if (s_connected) {
        esp_mqtt_client_unsubscribe(s_client, tx);
        esp_mqtt_client_unsubscribe(s_client, rx);
        subscribe_mode(s_mode);
    }
}

void psk_start(void)
{
    s_spots = heap_caps_calloc(PSK_MAX_SPOTS, sizeof(psk_spot_t), MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    if (!s_spots || !s_lock) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    copy_station();

    nvs_handle_t h;
    uint8_t m;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "mode", &m) == ESP_OK && m <= PSK_MODE_GRID) {
            s_mode = m;
        }
        uint16_t age;
        if (nvs_get_u16(h, "age", &age) == ESP_OK && age >= 60 && age <= 3600) {
            s_age_s = age;
        }
        nvs_close(h);
    }

    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = BROKER,
        .session.keepalive = 60,
        .network.reconnect_timeout_ms = 15000,
        .buffer.size = 2048,
    };
    s_client = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_mqtt, NULL);
    // Hold off until Wi-Fi has an address; after that the client reconnects by itself.
    xTaskCreate(start_when_online, "psk_start", 3072, NULL, 3, NULL);
}

psk_mode_t psk_mode(void) { return s_mode; }

const char *psk_mode_label(void) { return s_mode == PSK_MODE_GRID ? s_grid : s_call; }

void psk_set_mode(psk_mode_t mode)
{
    if (mode == s_mode || !s_lock) {
        return;
    }
    psk_mode_t old = s_mode;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_mode = mode;
    s_count = 0;
    s_gen++;
    xSemaphoreGive(s_lock);

    if (s_connected) {
        char tx[96], rx[96];
        mode_topics(old, tx, rx);
        esp_mqtt_client_unsubscribe(s_client, tx);
        esp_mqtt_client_unsubscribe(s_client, rx);
        subscribe_mode(mode);
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "mode", (uint8_t)mode);
        nvs_commit(h);
        nvs_close(h);
    }
}

bool psk_connected(void) { return s_connected; }

int psk_window_s(void) { return s_age_s; }

void psk_set_age_s(int seconds)
{
    if (seconds < 60 || seconds > 3600 || seconds == s_age_s) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_age_s = seconds;
    s_gen++;              // shorter age: expiry on the next read drops the old ones
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u16(h, "age", (uint16_t)seconds);
        nvs_commit(h);
        nvs_close(h);
    }
}

int psk_get_spots(psk_spot_t *out, int max)
{
    if (!s_lock) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    expire_locked(time(NULL));
    int n = s_count < max ? s_count : max;
    memcpy(out, s_spots, n * sizeof(psk_spot_t));
    xSemaphoreGive(s_lock);
    return n;
}

uint32_t psk_generation(void)
{
    // Expiry also changes the list, so check it here too.
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        expire_locked(time(NULL));
        xSemaphoreGive(s_lock);
    }
    return s_gen;
}
