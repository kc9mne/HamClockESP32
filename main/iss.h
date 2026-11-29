#pragma once
#include <stdbool.h>
#include <time.h>

// ISS tracking from a CelesTrak TLE (refreshed every 12 hours, cached in flash so it keeps working
// offline) propagated on the board with SGP4.

void iss_start(void);

// True once a TLE has been loaded (from the network or from flash).
bool iss_ready(void);

// Sub-satellite point and altitude at time t.
bool iss_position(double t, double *lat_deg, double *lon_deg, double *alt_km);

typedef struct {
    time_t aos, los;     // rise and set (elevation crosses 0 deg), UTC
    time_t tmax;         // time of highest elevation
    float max_el;        // degrees
    bool in_progress;    // the ISS is above the horizon right now
} iss_pass_t;

// Next pass over the observer reaching at least min_el degrees, searching 24 hours ahead.
bool iss_next_pass(time_t now, double lat_deg, double lon_deg, float min_el, iss_pass_t *out);
