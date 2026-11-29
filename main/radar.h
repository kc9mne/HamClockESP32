#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// NWS NEXRAD radar loop (radar.weather.gov RIDGE "standard" 600x550 animated GIF) for the site
// nearest the station grid. Downloads only while the radar page asks for it.

typedef struct {
    const char *id;     // "KMKX"
    float lat, lon;
    const char *name;   // "Milwaukee"
} nexrad_site_t;

extern const nexrad_site_t nexrad_sites[];
extern const int nexrad_site_count;

void radar_start(void);

// Nearest site to the station grid, and its distance in km.
const nexrad_site_t *radar_site(double *km);

// While active, a fresh loop is fetched now (if the last is over 5 minutes old) and every
// 5 minutes after.
void radar_set_active(bool active);
// Fetch now regardless of age.
void radar_refresh(void);

// Hands over the newest downloaded GIF if there is one the caller hasn't taken yet.
// The caller owns *data afterwards and frees it with heap_caps_free().
bool radar_take(uint8_t **data, size_t *len, time_t *fetched_at, const char **site_id);

typedef enum { RADAR_IDLE, RADAR_LOADING, RADAR_FAILED } radar_state_t;
radar_state_t radar_state(void);
