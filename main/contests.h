#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Upcoming contests from WA7BNM's contest calendar (contestcalendar.com RSS, refreshed hourly).

#define CONTEST_MAX 48

typedef struct {
    char name[56];
    char when[72];        // as published, e.g. "0000Z, Nov 28 to 2400Z, Nov 29"
    time_t start, end;    // first start and last end across all its periods (UTC)
    bool running;         // inside one of its periods right now
} contest_t;

void contests_start(void);
// Current list sorted by start time, finished ones removed; returns how many.
int contests_get(contest_t *out, int max);
uint32_t contests_generation(void);

// Parses a calendar time description. Exposed for testing. Returns the number of periods found
// (0 if it couldn't be parsed); *start/*end span all of them. `now` picks the year.
int contests_parse_when(const char *when, time_t now, time_t *start, time_t *end, bool *running);
