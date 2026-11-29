#pragma once
#include <stdint.h>

#define MAP_W 800
#define MAP_H 400

enum { MAP_OCEAN = 0, MAP_LAND = 1, MAP_ICE = 2, MAP_COAST = 3, MAP_LAKE = 4 };

// 4 bits per pixel, high nibble first, rows top (90N) to bottom (90S), columns 180W to 180E.
extern const uint8_t map_classes[MAP_W * MAP_H / 2];

static inline uint8_t map_class_at(int x, int y)
{
    uint8_t b = map_classes[(y * MAP_W + x) >> 1];
    return (x & 1) ? (b & 0x0F) : (b >> 4);
}
