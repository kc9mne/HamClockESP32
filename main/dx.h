#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// DX cluster spots over telnet, placed on the map by callsign prefix (cty.dat).

#define DX_WINDOW_S  (30 * 60)
#define DX_MAX_SPOTS 300

typedef struct {
    time_t t;              // when we received it (latest, if re-spotted)
    float lat, lon;        // DX station, from its prefix
    uint32_t freq_hz;
    uint8_t band;          // PSK_BAND_* (shared band list and colours)
    char call[14];         // DX station
    char spotter[14];
    char comment[32];
} dx_spot_t;

void dx_start(void);
bool dx_connected(void);
const char *dx_node(void);    // "host:port" being used
int dx_get_spots(dx_spot_t *out, int max);   // newest first
uint32_t dx_generation(void);
