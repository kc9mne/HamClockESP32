#pragma once
#include <stdbool.h>
#include "lvgl.h"

// Swipeable full-screen pages. Page 0 is the clock; swipe left for the next page, right for the
// previous one. All pages keep running in the background; on_show/on_hide let a page start or stop
// work that only matters while it's visible.

typedef void (*page_cb_t)(void);

// Registers the already-built clock screen as page 0. Call with the LVGL lock held.
void pages_init(lv_obj_t *clock_screen);

// Adds a page and returns its screen to build into. key is saved with the user's page choices
// (keep it stable); name is shown in Settings. Call with the LVGL lock held, before pages_finish().
lv_obj_t *pages_add(const char *key, const char *name, page_cb_t on_show, page_cb_t on_hide);

// Draws the page-indicator dots on every page, applies the saved page choices and shows the
// start page.
void pages_finish(void);

// Page choices (Settings > Pages). Pages switched off are skipped when swiping. The start page
// and Settings can't be switched off.
int pages_count(void);
const char *pages_name(int i);
bool pages_is_on(int i);
bool pages_is_locked(int i);
int pages_home(void);
void pages_set_on(int i, bool on);
void pages_set_home(int i);

int pages_current(void);

// Switches to the page whose screen is scr (from pages_add).
void pages_show(lv_obj_t *scr);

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
void page_gps_build(void);
void page_wsjtx_build(void);
lv_obj_t *page_wsjtx_screen(void);
