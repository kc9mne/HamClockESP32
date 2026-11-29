#include "station.h"

#include <ctype.h>
#include <string.h>

#include "config.h"
#include "esp_log.h"
#include "nvs.h"
#include "sun.h"

static const char *TAG = "station";
#define NVS_NS "station"

static char s_call[16] = STATION_CALLSIGN;
static char s_grid[8] = STATION_GRID;
static volatile uint32_t s_gen;

static void normalise(char *call, char *grid)
{
    for (char *p = call; *p; p++) *p = toupper((unsigned char)*p);
    // Maidenhead convention: field and square upper case, subsquare lower case (EN52wa).
    for (int i = 0; grid[i]; i++) {
        grid[i] = i < 4 ? toupper((unsigned char)grid[i]) : tolower((unsigned char)grid[i]);
    }
}

bool station_call_valid(const char *call)
{
    // Letters, digits and '/', 3-12 characters, with at least one digit and one letter.
    size_t n = strlen(call);
    bool digit = false, alpha = false;
    if (n < 3 || n > 12) return false;
    for (size_t i = 0; i < n; i++) {
        if (isdigit((unsigned char)call[i])) digit = true;
        else if (isalpha((unsigned char)call[i])) alpha = true;
        else if (call[i] != '/') return false;
    }
    return digit && alpha;
}

bool station_grid_valid(const char *grid)
{
    size_t n = strlen(grid);
    double lat, lon;
    return (n == 4 || n == 6) && maidenhead_to_latlon(grid, &lat, &lon);
}

void station_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        char call[sizeof(s_call)], grid[sizeof(s_grid)];
        size_t lc = sizeof(call), lg = sizeof(grid);
        if (nvs_get_str(h, "call", call, &lc) == ESP_OK && nvs_get_str(h, "grid", grid, &lg) == ESP_OK &&
            station_call_valid(call) && station_grid_valid(grid)) {
            strcpy(s_call, call);
            strcpy(s_grid, grid);
        }
        nvs_close(h);
    }
    normalise(s_call, s_grid);
    ESP_LOGI(TAG, "%s in %s", s_call, s_grid);
}

const char *station_call(void) { return s_call; }
const char *station_grid(void) { return s_grid; }
uint32_t station_generation(void) { return s_gen; }

bool station_latlon(double *lat, double *lon)
{
    return maidenhead_to_latlon(s_grid, lat, lon);
}

bool station_set(const char *call, const char *grid)
{
    char c[sizeof(s_call)], g[sizeof(s_grid)];
    if (strlen(call) >= sizeof(c) || strlen(grid) >= sizeof(g)) return false;
    strcpy(c, call);
    strcpy(g, grid);
    normalise(c, g);
    if (!station_call_valid(c) || !station_grid_valid(g)) return false;

    // Not locked: station_set() and every reader run on the LVGL task. Other modules take their
    // own copies when told about the change (see psk_station_changed()).
    strcpy(s_call, c);
    strcpy(s_grid, g);
    s_gen++;

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "call", s_call);
        nvs_set_str(h, "grid", s_grid);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "changed to %s in %s", s_call, s_grid);
    return true;
}
