#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// N0NBH (hamqsl.com) band-condition groups, in display order.
#define SOLAR_BANDS 4
extern const char *const solar_band_names[SOLAR_BANDS];   // "80m-40m", ...
enum { BAND_UNKNOWN = 0, BAND_POOR, BAND_FAIR, BAND_GOOD };

// Space-weather snapshot from NOAA SWPC. Each have_* flag is set once that feed has been read
// successfully; values are kept from the last good fetch if a later one fails.
typedef struct {
    bool have_sfi;   int sfi;           // 10.7 cm solar flux, sfu
    bool have_kp;    float kp; int a;   // planetary Kp (3-hour) and running A index
    bool have_xray;  double xray;       // GOES 0.1-0.8 nm long-channel flux, W/m^2
    bool have_wind;  int wind_kms;      // solar wind proton speed
    bool have_mag;   int bt, bz;        // interplanetary magnetic field, nT (Bz in GSM)
    bool have_bands;                    // N0NBH calculated HF conditions
    uint8_t band_day[SOLAR_BANDS], band_night[SOLAR_BANDS];   // BAND_*
    time_t bands_at, sfi_at, kp_at;     // when each of those last arrived

    // Last good SFI/Kp saved in flash, used for the on-board band estimate when offline.
    bool have_cached;  int cached_sfi; float cached_kp; time_t cached_at;

    time_t updated;                   // last time any feed was read successfully (0 = never)
    uint32_t generation;                // bumps on every update, so the UI knows to redraw
} solar_t;

// Starts a background task that fetches the feeds once the clock is set, then every 10 minutes.
void solar_start(void);

// Copies the latest snapshot.
void solar_get(solar_t *out);

// Rough on-board HF conditions from solar flux and planetary K, in the same Good/Fair/Poor
// groups as N0NBH. Used when the N0NBH feed is unavailable.
void solar_estimate_bands(int sfi, float kp, uint8_t day[SOLAR_BANDS], uint8_t night[SOLAR_BANDS]);

// "B3.9", "M1.2", ... from a long-channel X-ray flux.
void solar_xray_class(double flux, char *buf, int len);
