#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Amateur satellite tracking. Elements come from AMSAT's daily bare TLE file (~95 satellites),
// refreshed every 12 hours and cached in flash so tracking keeps working offline. Positions are
// propagated on the board with SGP4; next passes over the station are worked out in the
// background every 10 minutes.

#define SAT_MAX       128
#define SAT_MAX_SEL   12     // satellites shown on the map at once
#define SAT_MIN_EL    10.0f  // passes lower than this aren't listed
#define SAT_ISS_NORAD 25544

typedef struct {
    time_t aos, los;     // rise and set (elevation crosses 0 deg), UTC
    time_t tmax;         // time of highest elevation
    float max_el;        // degrees
} sat_pass_t;

typedef struct {
    char name[24];
    int norad;
    bool selected;       // shown on the map
    bool featured;       // track + footprint on the map, next pass in the header
    bool have_pass;      // a pass >= SAT_MIN_EL within 24 h
    sat_pass_t pass;
} sat_info_t;

void sat_start(void);

int sat_count(void);
bool sat_info(int idx, sat_info_t *out);
bool sat_position(int idx, double t, double *lat, double *lon, double *alt_km);

void sat_set_selected(int idx, bool on);
void sat_set_featured(int idx);
int sat_featured(void);                 // index, or -1 if none loaded

// Bumps when elements, passes or the selection change.
uint32_t sat_generation(void);

// Recompute passes now (after the station grid changes).
void sat_recompute(void);
