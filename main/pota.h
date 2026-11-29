#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Parks On The Air activator spots from api.pota.app, refreshed every two minutes.

#define POTA_MAX_SPOTS 250

typedef struct {
    time_t spot_time;      // UTC time of the latest spot
    float lat, lon;        // the park
    uint32_t freq_khz;
    uint8_t band;          // PSK_BAND_* (shared band list and colours)
    char call[14];
    char mode[8];
    char park[12];         // reference, e.g. "US-12664"
} pota_spot_t;

void pota_start(void);
// Copies the current spots, newest first; returns how many.
int pota_get_spots(pota_spot_t *out, int max);
uint32_t pota_generation(void);
// When the list was last refreshed successfully (0 = never).
time_t pota_updated(void);
