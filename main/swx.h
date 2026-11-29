#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Space-weather history for the charts page (NOAA SWPC). Oldest first in every array; a value of
// NAN means no data for that slot.

#define SWX_KP_N    24     // 3-hourly planetary Kp, last 3 days
#define SWX_SFI_N   30     // daily 10.7 cm flux (noon reading), last 30 days
#define SWX_XRAY_N  72     // GOES 0.1-0.8 nm, 5-minute max, last 6 hours (log10 W/m^2)
#define SWX_WIND_N  96     // solar wind, 15-minute means, last 24 hours

typedef struct {
    float kp[SWX_KP_N];
    float sfi[SWX_SFI_N];
    float xray_log[SWX_XRAY_N];
    float wind[SWX_WIND_N];      // km/s
    float bz[SWX_WIND_N];        // nT, GSM
    time_t updated;              // last successful refresh of anything (0 = never)
    uint32_t generation;
} swx_t;

void swx_start(void);
// Copies the latest history (the struct is ~1.5 KB).
void swx_get(swx_t *out);
uint32_t swx_generation(void);

// The solar-wind history is ~4 MB to download (it saturates the Wi-Fi for a minute), so it's only
// fetched while the space-weather page is open. The small feeds refresh in the background.
void swx_set_active(bool active);
