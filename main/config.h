#pragma once
// Defaults. Callsign, grid, time zone and brightness can all be changed on the touch screen.

#define STATION_CALLSIGN "KC9MNE"
#define STATION_GRID     "EN52"     // 4 or 6 character Maidenhead locator

// POSIX TZ string for local time. America/Chicago:
#define LOCAL_TZ         "CST6CDT,M3.2.0,M11.1.0"
#define LOCAL_TZ_LABEL   "LOCAL"

// GitHub repository whose releases the clock updates itself from (owner/name).
#define FW_REPO          "kc9mne/HamClockESP32"

#define NTP_SERVER       "pool.ntp.org"
#define BACKLIGHT_PERCENT 80