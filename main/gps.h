#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Serial NMEA GPS on the board's UART1 connector (HY2.0-4P: board RX = IO48, TX = IO47; on the
// 5" set the DIP switch to "1"/UART1, the 10.1" has no switch). Works with any receiver that sends
// standard RMC/GGA sentences, e.g. u-blox NEO-6M/7M/M8N or ATGM336H modules, at GPS_BAUD.

#define GPS_UART_RX_PIN 48
#define GPS_UART_TX_PIN 47
#define GPS_BAUD        9600

typedef struct {
    bool data;           // NMEA sentences are arriving
    bool fix;            // receiver reports a valid position fix
    int sats;            // satellites used in the fix
    double lat, lon;     // degrees, valid when fix
    time_t last_time;    // last UTC time decoded from the receiver (0 = none yet)
    int fix_type;        // from GSA: 0 unknown, 1 none, 2 = 2D, 3 = 3D
    float hdop;          // horizontal dilution of precision, 0 = unknown
    float alt_m;         // altitude above mean sea level (GGA), valid with a 3D fix
    float speed_kmh;     // ground speed (RMC)
    bool have_alt;
} gps_status_t;

// One satellite in view, from GSV (and GSA for whether it's used in the fix).
typedef enum { GPS_SYS_GPS, GPS_SYS_GLONASS, GPS_SYS_GALILEO, GPS_SYS_BEIDOU, GPS_SYS_QZSS, GPS_SYS_OTHER, GPS_SYS_COUNT } gps_sys_t;
typedef struct {
    uint8_t sys;         // gps_sys_t
    uint8_t prn;
    int8_t elev;         // degrees, -1 = unknown
    int16_t az;          // degrees, -1 = unknown
    int8_t snr;          // dB-Hz, -1 = not tracking
    bool used;
} gps_sat_t;
#define GPS_MAX_SATS 48

void gps_start(void);
void gps_status(gps_status_t *out);
// Satellites in view (up to max); returns how many were written.
int gps_sats(gps_sat_t *out, int max);

// When true, the GPS sets the system clock.
void gps_set_time_master(bool on);
// True if the GPS set the clock within the last minute.
bool gps_time_ok(void);
