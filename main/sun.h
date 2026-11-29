#pragma once
#include <stdbool.h>
#include <time.h>

typedef struct {
    double declination_deg;  // latitude of the subsolar point
    double subsolar_lon_deg; // longitude of the subsolar point, -180..180
    double eot_min;          // equation of time, minutes
} sun_pos_t;

// Solar position for a UTC instant (NOAA low-precision algorithm, good to ~1 arc-minute).
void sun_position(time_t t, sun_pos_t *out);

// Sunrise and sunset (UTC, as time_t) for the UTC day containing t at the given location.
// Returns false during polar day or night, when the sun doesn't cross the horizon.
bool sun_rise_set(time_t t, double lat_deg, double lon_deg, time_t *rise, time_t *set);

// Moon phase from the mean synodic month (good to within about half a day).
// illum: illuminated fraction 0..1; age_days: days since new moon; name: short phase name.
void moon_phase(time_t t, double *illum, double *age_days, const char **name);

// "2026-11-29T20:39:16" (optionally with a trailing Z), always UTC -> time_t. 0 if malformed.
time_t utc_parse_iso(const char *s);

// Days since 1970-01-01 for a civil UTC date.
long days_from_civil(int y, int m, int d);

// Latitude/longitude to a 6-character Maidenhead locator, e.g. "EN52wa".
void latlon_to_maidenhead(double lat_deg, double lon_deg, char out[7]);

// Maidenhead grid square (4 or 6 characters) to the centre of that square.
bool maidenhead_to_latlon(const char *grid, double *lat_deg, double *lon_deg);
