#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Listens for WSJT-X (and JTDX / MSHV, which speak the same protocol) on UDP port 2237: both
// packets sent straight to the clock's IP and the multicast group below, so the clock can share
// WSJT-X with JTAlert, GridTracker or a logger. In WSJT-X: Settings > Reporting > UDP Server.

#define WSJTX_PORT      2237
#define WSJTX_MCAST     "239.255.0.1"

typedef struct {
    bool alive;               // heard from WSJT-X in the last minute
    char id[24];              // instance name, e.g. "WSJT-X"
    char mode[8];             // "FT8", "FT4", ...
    uint64_t dial_hz;
    bool tx_enabled, transmitting, decoding;
    char dx_call[14];         // who WSJT-X is working
    char de_call[14], de_grid[8];
    time_t last;              // when the last packet arrived (0 = never)
    uint32_t packets;
} wsjtx_status_t;

typedef struct {
    char call[14];
    char grid[5];             // "" if they haven't sent one; the position is then from the prefix
    float lat, lon;
    bool have_pos, from_grid;
    int8_t snr;
    uint8_t band;             // PSK_BAND_*
    char mode[6];
    time_t at;                // last decoded
    bool cq;                  // their latest message was a CQ
    bool to_me;               // they called the station's callsign
    bool logged;              // a QSO with them was logged this session
    char msg[40];             // their latest message
} wsjtx_station_t;

void wsjtx_start(void);
void wsjtx_status(wsjtx_status_t *out);
// Stations decoded in the last max_age_s seconds, newest first. Returns how many were written.
int wsjtx_heard(wsjtx_station_t *out, int max, int max_age_s);
// QSOs logged since start-up, newest first.
int wsjtx_logged(wsjtx_station_t *out, int max);
// Bumps whenever anything above changes.
uint32_t wsjtx_generation(void);
