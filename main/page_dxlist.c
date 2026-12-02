// Page: DX cluster spots as a list, newest first.

#include <math.h>
#include <stdio.h>
#include <time.h>

#include "cty.h"
#include "display.h"
#include "dx.h"
#include "esp_heap_caps.h"
#include "pages.h"
#include "psk.h"
#include "settings.h"
#include "station.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define MAX_ROWS 40
#define ROW_H    26

// Column x positions and widths
enum { C_TIME = 10, C_FREQ = 66, C_CALL = 160, C_CTRY = 290, C_KM = 450, C_SPOT = 520, C_CMT = 630 };

static lv_obj_t *s_list, *s_status, *s_km_hdr;
static lv_timer_t *s_timer;
static uint32_t s_gen = UINT32_MAX;
static dx_spot_t *s_spots;

static lv_obj_t *cell(lv_obj_t *row, int x, int w, uint32_t colour, const char *text)
{
    lv_obj_t *l = lv_label_create(row);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_obj_set_pos(l, x, 5);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_label_set_text(l, text);
    return l;
}

static void rebuild(void)
{
    int n = dx_get_spots(s_spots, MAX_ROWS);
    lv_obj_clean(s_list);
    double home_lat, home_lon;
    bool home = station_latlon(&home_lat, &home_lon);
    for (int i = 0; i < n; i++) {
        const dx_spot_t *sp = &s_spots[i];
        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, DISPLAY_W - 20, ROW_H);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x16213A), 0);
        lv_obj_set_style_bg_opa(row, i % 2 ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        char buf[48];
        struct tm u;
        gmtime_r(&sp->t, &u);
        snprintf(buf, sizeof(buf), "%02d%02dZ", u.tm_hour, u.tm_min);
        cell(row, C_TIME, 54, COL_DIM, buf);
        snprintf(buf, sizeof(buf), "%.1f", sp->freq_hz / 1000.0);
        cell(row, C_FREQ, 90, COL_TEXT, buf);
        cell(row, C_CALL, 126, psk_band_colours[sp->band], sp->call);

        cty_result_t loc;
        cell(row, C_CTRY, 156, COL_TEXT, cty_lookup(sp->call, &loc) ? loc.entity->name : "");
        if (home) {
            const double r = M_PI / 180.0;
            double c = sin(home_lat * r) * sin(sp->lat * r) + cos(home_lat * r) * cos(sp->lat * r) * cos((sp->lon - home_lon) * r);
            snprintf(buf, sizeof(buf), "%d", settings_dist(6371.0 * acos(c > 1 ? 1 : c < -1 ? -1 : c)));
            cell(row, C_KM, 64, COL_DIM, buf);
        }
        cell(row, C_SPOT, 106, COL_DIM, sp->spotter);
        cell(row, C_CMT, DISPLAY_W - 20 - C_CMT - 4, COL_DIM, sp->comment);
    }
    if (n) lv_label_set_text_fmt(s_status, "%d spots   %s", n, dx_node());
    else lv_label_set_text(s_status, dx_connected() ? "waiting for spots..." : "not connected to a cluster");
}

static void poll(lv_timer_t *t)
{
    uint32_t g = dx_generation();
    if (g == s_gen) return;
    // Don't yank the list out from under someone reading further down it.
    if (lv_obj_get_scroll_y(s_list) > 0) return;
    s_gen = g;
    rebuild();
}

static void on_show(void)
{
    lv_label_set_text(s_km_hdr, settings_dist_unit());
    s_gen = UINT32_MAX;
    poll(NULL);
    s_timer = lv_timer_create(poll, 2000, NULL);
}

static void on_hide(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

static lv_obj_t *header(lv_obj_t *scr, int x, const char *t)
{
    lv_obj_t *l = lv_label_create(scr);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(COL_DIM), 0);
    lv_obj_set_pos(l, 10 + x, 46);
    lv_label_set_text(l, t);
    return l;
}

void page_dxlist_build(void)
{
    s_spots = heap_caps_malloc(MAX_ROWS * sizeof(dx_spot_t), MALLOC_CAP_SPIRAM);
    lv_obj_t *scr = pages_add("dx", "DX spots", on_show, on_hide);

    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_pos(t, 16, 10);
    lv_label_set_text(t, "DX cluster spots");
    s_status = lv_label_create(scr);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(s_status, "");
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -16, 14);

    header(scr, C_TIME, "UTC");
    header(scr, C_FREQ, "kHz");
    header(scr, C_CALL, "DX");
    header(scr, C_CTRY, "Country");
    s_km_hdr = header(scr, C_KM, "km");
    header(scr, C_SPOT, "Spotter");
    header(scr, C_CMT, "Comment");

    // Scrolls vertically; sideways swipes still go to the page switcher.
    s_list = lv_obj_create(scr);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_pos(s_list, 10, 68);
    lv_obj_set_size(s_list, DISPLAY_W - 20, DISPLAY_H - 68 - 24);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_ACTIVE);
}
