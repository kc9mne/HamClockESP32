#pragma once
#include "lvgl.h"

// Swipeable full-screen pages. Page 0 is the clock; swipe left for the next page, right for the
// previous one. All pages keep running in the background; on_show/on_hide let a page start or stop
// work that only matters while it's visible.

typedef void (*page_cb_t)(void);

// Registers the already-built clock screen as page 0. Call with the LVGL lock held.
void pages_init(lv_obj_t *clock_screen);

// Adds a page and returns its screen to build into. Call with the LVGL lock held, before
// pages_finish().
lv_obj_t *pages_add(page_cb_t on_show, page_cb_t on_hide);

// Draws the page-indicator dots on every page.
void pages_finish(void);

int pages_current(void);

// The pages themselves (page_*.c).
void page_beacons_build(void);
void page_contests_build(void);
void page_dxlist_build(void);
void page_ota_build(void);
void page_settings_build(void);
void page_spacewx_build(void);
void page_bandplan_build(void);
void page_radar_build(void);
void page_sats_build(void);
