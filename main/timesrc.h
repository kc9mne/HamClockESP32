#pragma once
#include <stdbool.h>

// Where the clock (and, for GPS, the station location) comes from.
typedef enum { TIMESRC_NTP = 0, TIMESRC_GPS = 1 } timesrc_t;

// Loads the saved choice and applies it (turns SNTP on or off). Call after net_start().
void timesrc_start(void);

timesrc_t timesrc_get(void);
// Saves and applies a new source.
void timesrc_set(timesrc_t src);

// True when the clock has been set by the current source and is still being kept up to date.
bool timesrc_clock_ok(void);
