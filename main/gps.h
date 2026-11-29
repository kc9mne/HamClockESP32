#pragma once
#include <stdbool.h>
#include <time.h>

// Serial NMEA GPS on the board's UART1 connector (HY2.0-4P: board RX = IO48, TX = IO47; set the
// DIP switch to "1"/UART1). Works with any receiver that sends standard RMC/GGA sentences, e.g.
// u-blox NEO-6M/7M/M8N or ATGM336H modules, at GPS_BAUD.

#define GPS_UART_RX_PIN 48
#define GPS_UART_TX_PIN 47
#define GPS_BAUD        9600

typedef struct {
    bool data;           // NMEA sentences are arriving
    bool fix;            // receiver reports a valid position fix
    int sats;            // satellites used in the fix
    double lat, lon;     // degrees, valid when fix
    time_t last_time;    // last UTC time decoded from the receiver (0 = none yet)
} gps_status_t;

void gps_start(void);
void gps_status(gps_status_t *out);

// When true, the GPS sets the system clock.
void gps_set_time_master(bool on);
// True if the GPS set the clock within the last minute.
bool gps_time_ok(void);
