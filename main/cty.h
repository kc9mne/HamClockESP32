#pragma once
#include <stdbool.h>
#include <stdint.h>

// Callsign -> DXCC entity and approximate location, from AD1C's cty.dat.

typedef struct {
    const char *name;
    uint8_t cont;              // 0 NA, 1 SA, 2 EU, 3 AF, 4 AS, 5 OC, 6 AN
    int16_t lat100, lon100;    // degrees x100, east positive
} cty_entity_t;

typedef struct {
    const char *key;
    uint16_t entity;
    uint8_t has_ll;            // lat/lon below override the entity's
    int16_t lat100, lon100;
} cty_prefix_t;

extern const cty_entity_t cty_entities[];
extern const int cty_entities_count;
extern const cty_prefix_t cty_prefixes[], cty_exact[];
extern const int cty_prefixes_count, cty_exact_count;

typedef struct {
    const cty_entity_t *entity;
    float lat, lon;
} cty_result_t;

// Looks up a callsign (portable forms like DL/W1ABC, W1ABC/P and W1ABC/6 are handled).
// US calls are placed by their call-area digit rather than at the country's centre.
bool cty_lookup(const char *call, cty_result_t *out);

extern const char *const cty_cont_names[7];
