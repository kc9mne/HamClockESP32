#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Portable-operation programs (POTA, SOTA, WWFF, IOTA, WWBOTA): live spots and planned
// activations ("alerts"), both from the Spothole aggregator (spothole.app). Spots refresh every
// two minutes and alerts every 15, but only while the page wants them (plus once at start-up).

typedef enum { OTA_POTA, OTA_SOTA, OTA_WWFF, OTA_IOTA, OTA_BOTA, OTA_PROGS } ota_prog_t;

extern const char *const ota_prog_names[OTA_PROGS];   // "POTA", ..., "BOTA"
extern const uint32_t ota_prog_colours[OTA_PROGS];

#define OTA_MAX_SPOTS  120
#define OTA_MAX_ALERTS 150

typedef struct {
    time_t t;              // spot: when spotted; alert: planned start
    time_t end;            // alert: planned end (0 = not given)
    float lat, lon;        // the reference's location (valid if has_loc)
    bool has_loc;
    uint8_t prog;          // ota_prog_t of the reference shown
    uint8_t progs;         // bit per program the activation counts for
    uint8_t band;          // PSK_BAND_* (spots only)
    uint32_t freq_khz;     // spots only
    char call[16];
    char mode[8];
    char ref[14];          // "US-1234", "W0C/FR-001", "NA-001"
    char name[40];         // reference name, ASCII
    char extra[48];        // alert: frequencies/modes and comment
} ota_item_t;

void ota_start(void);
// While active, keeps the data fresh.
void ota_set_active(bool active);

// Copies spots (newest first) or alerts (soonest first); returns how many.
int ota_get(bool alerts, ota_item_t *out, int max);
uint32_t ota_generation(void);
// When each list was last refreshed (0 = never), and whether the last attempt failed.
time_t ota_updated(bool alerts);
bool ota_failed(bool alerts);
