#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// NWS radar loops (radar.weather.gov RIDGE "standard" animated GIFs) at three zoom levels:
// the NEXRAD site nearest the station grid, the regional mosaic covering it, or the whole
// continental US. Downloads only while the radar page asks for them.

typedef struct {
    const char *id;     // "KMKX"
    float lat, lon;
    const char *name;   // "Milwaukee"
} nexrad_site_t;

extern const nexrad_site_t nexrad_sites[];
extern const int nexrad_site_count;

typedef enum { RADAR_LOCAL, RADAR_REGION, RADAR_NATIONAL, RADAR_VIEWS } radar_view_t;

void radar_start(void);

// Nearest site to the station grid, and its distance in km.
const nexrad_site_t *radar_site(double *km);

// Human-readable description of a view for the current grid, e.g. "KMKX  Milwaukee",
// "Central Great Lakes", "Continental US".
void radar_view_name(radar_view_t v, char *buf, size_t n);

// Selects the view to show (saved in flash). A loop already fetched within the last 5 minutes
// is reused; otherwise it's downloaded.
void radar_set_view(radar_view_t v);
radar_view_t radar_view(void);

// While active, the current view is kept fresh (re-fetched when over 5 minutes old).
void radar_set_active(bool active);
// Fetch the current view now regardless of age.
void radar_refresh(void);

// If there's a loop for the current view the caller hasn't taken yet, hands over a copy.
// The caller owns *data and frees it with heap_caps_free().
bool radar_take(uint8_t **data, size_t *len, time_t *fetched_at, radar_view_t *view);

typedef enum { RADAR_IDLE, RADAR_LOADING, RADAR_FAILED } radar_state_t;
radar_state_t radar_state(void);
