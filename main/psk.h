#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Live PSKReporter spots for the home callsign, from the public MQTT feed at mqtt.pskreporter.info.
// heard_me = a transmission from "us" (our callsign, or any station in our grid square) was decoded
// elsewhere; otherwise "we" decoded someone. The spot's position is always the other station.

#define PSK_DEFAULT_AGE_S (5 * 60)    // spots are dropped this long after their last report
#define PSK_MAX_SPOTS 5000            // EN52 measured at ~220 new stations a minute

typedef struct {
    time_t t;              // time of the most recent report for this station/band/direction
    float lat, lon;        // the other station's location
    float km;              // great-circle distance from the home grid
    uint32_t freq_hz;
    int8_t snr;
    uint8_t band;          // PSK_BAND_*
    bool heard_me;
    char call[14];         // the other station
} psk_spot_t;

enum {
    PSK_BAND_160, PSK_BAND_80, PSK_BAND_60, PSK_BAND_40, PSK_BAND_30, PSK_BAND_20, PSK_BAND_17,
    PSK_BAND_15, PSK_BAND_12, PSK_BAND_10, PSK_BAND_6, PSK_BAND_OTHER, PSK_BAND_COUNT
};
extern const char *const psk_band_names[PSK_BAND_COUNT];   // "160m", ...
extern const uint32_t psk_band_colours[PSK_BAND_COUNT];    // 0xRRGGBB

// What to watch: our own callsign, or every station in our 4-character grid square.
typedef enum { PSK_MODE_CALL = 0, PSK_MODE_GRID = 1 } psk_mode_t;

// Starts the MQTT client (it connects and reconnects on its own once Wi-Fi is up).
void psk_start(void);

bool psk_connected(void);

// How long spots stay on the map after their last report, seconds. The setter saves to flash.
int psk_window_s(void);
void psk_set_age_s(int seconds);

psk_mode_t psk_mode(void);
const char *psk_mode_label(void);     // "KC9MNE" or "EN52"
// Switches mode, clears the spot list and saves the choice to flash.
void psk_set_mode(psk_mode_t mode);

// Re-reads the callsign/grid after station_set(), clears the spots and resubscribes.
void psk_station_changed(void);

// Copies the current spots (expired ones removed) into out; returns how many.
int psk_get_spots(psk_spot_t *out, int max);

// Bumps whenever the spot list changes.
uint32_t psk_generation(void);
