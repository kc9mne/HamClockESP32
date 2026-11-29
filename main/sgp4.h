#pragma once
#include <stdbool.h>
#include <time.h>

// Near-earth SGP4 orbit propagation (Spacetrack Report #3 as revised by Vallado et al. 2006),
// enough for low-earth satellites such as the ISS. Deep-space objects (period >= 225 minutes)
// are rejected rather than propagated wrongly. Plain C with no ESP-IDF dependencies so it can be
// tested on a desktop.

typedef struct {
    // From the TLE
    double epoch_unix;               // TLE epoch, seconds since 1970 UTC
    double bstar, inclo, nodeo, ecco, argpo, mo, no;   // radians, rad/min
    // Derived at init
    int isimp;
    double aycof, con41, cc1, cc4, cc5, d2, d3, d4, delmo, eta, argpdot, omgcof, sinmao,
           t2cof, t3cof, t4cof, t5cof, x1mth2, x7thm1, mdot, nodedot, xlcof, xmcof, nodecf;
} sgp4_sat_t;

// Parses the two element lines and initialises the propagator. Returns false on a malformed or
// deep-space TLE.
bool sgp4_init_tle(sgp4_sat_t *sat, const char *line1, const char *line2);

// Position in the TEME frame, km, at a UTC instant. Returns false if the orbit has decayed.
bool sgp4_position(const sgp4_sat_t *sat, double unix_time, double r_km[3]);

// Sub-satellite point (geodetic, WGS-84) and height above the ellipsoid.
bool sgp4_subpoint(const sgp4_sat_t *sat, double unix_time, double *lat_deg, double *lon_deg, double *alt_km);

// Elevation of the satellite above the horizon seen from an observer at sea level, degrees.
bool sgp4_elevation(const sgp4_sat_t *sat, double unix_time, double obs_lat_deg, double obs_lon_deg, double *el_deg);
