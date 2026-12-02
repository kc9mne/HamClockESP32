// Page: NCDXF/IARU International Beacon Project, live.
//
// 18 beacons share five frequencies in a fixed 3-minute cycle. Each transmits for 10 s (its call,
// then four 1-second dashes at 100 W, 10 W, 1 W and 0.1 W), then moves up one band while the next
// beacon takes its place. So at any second the clock alone says who is on each frequency.

#include <math.h>
#include <stdio.h>
#include <time.h>

#include "display.h"
#include "greyline.h"
#include "pages.h"
#include "psk.h"
#include "settings.h"
#include "station.h"
#include "ui.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8

typedef struct {
    const char *call, *where;
    float lat, lon;
} beacon_t;

// In transmit order: at the top of each 3-minute cycle 4U1UN is on 14.100.
static const beacon_t s_beacons[18] = {
    {"4U1UN", "New York", 40.75f, -73.97f},     {"VE8AT", "Inuvik", 68.32f, -133.60f},
    {"W6WX", "California", 37.16f, -121.90f},   {"KH6RS", "Maui", 20.77f, -156.46f},
    {"ZL6B", "New Zealand", -41.06f, 175.58f},  {"VK6RBP", "W. Australia", -32.11f, 116.05f},
    {"JA2IGY", "Japan", 34.46f, 136.78f},       {"RR9O", "Novosibirsk", 54.98f, 82.90f},
    {"VR2B", "Hong Kong", 22.27f, 114.15f},     {"4S7B", "Sri Lanka", 6.90f, 79.86f},
    {"ZS6DN", "South Africa", -26.00f, 28.13f}, {"5Z4B", "Kenya", -1.25f, 36.88f},
    {"4X6TU", "Israel", 32.05f, 34.78f},        {"OH2B", "Finland", 60.32f, 24.05f},
    {"CS3B", "Madeira", 32.80f, -17.03f},       {"LU4AA", "Argentina", -34.62f, -58.43f},
    {"OA4B", "Peru", -12.07f, -77.05f},         {"YV5B", "Venezuela", 10.42f, -66.85f},
};

static const struct { const char *name, *freq; uint8_t band; } s_freqs[5] = {
    {"20m", "14.100", PSK_BAND_20}, {"17m", "18.110", PSK_BAND_17}, {"15m", "21.150", PSK_BAND_15},
    {"12m", "24.930", PSK_BAND_12}, {"10m", "28.200", PSK_BAND_10},
};

// The clock page's map at half size, against the right edge.
#define MAP_SW (MAP_W / 2)
#define MAP_SH (MAP_H / 2)
#define MAP_X (DISPLAY_W - 16 - MAP_SW)
#define MAP_Y UI_SY(64)

static lv_obj_t *s_call[5], *s_info[5], *s_dots[18], *s_dot_lbl[5], *s_next, *s_map;
static lv_timer_t *s_timer;
static time_t s_last;

static void dist_bearing(double lat1, double lon1, double lat2, double lon2, double *km, double *deg)
{
    const double r = M_PI / 180.0;
    double p1 = lat1 * r, p2 = lat2 * r, dl = (lon2 - lon1) * r;
    double c = sin(p1) * sin(p2) + cos(p1) * cos(p2) * cos(dl);
    *km = 6371.0 * acos(c > 1 ? 1 : c < -1 ? -1 : c);
    double b = atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)) / r;
    *deg = fmod(b + 360.0, 360.0);
}

static void map_pos(float lat, float lon, int *x, int *y)
{
    int mx, my;
    greyline_project(lat, lon, &mx, &my);
    *x = MAP_X + mx * MAP_SW / MAP_W;
    *y = MAP_Y + my * MAP_SH / MAP_H;
}

static void update(lv_timer_t *t)
{
    time_t now = time(NULL);
    if (now == s_last) return;
    s_last = now;
    int slot = (int)((now % 180) / 10);
    double home_lat, home_lon;
    bool home = station_latlon(&home_lat, &home_lon);

    for (int i = 0; i < 18; i++) {
        lv_obj_set_size(s_dots[i], 6, 6);
        lv_obj_set_style_bg_color(s_dots[i], lv_color_hex(0x9AA4B0), 0);
    }
    for (int f = 0; f < 5; f++) {
        // The beacon on band f is the one that started the cycle f slots earlier.
        int b = ((slot - f) % 18 + 18) % 18;
        const beacon_t *bc = &s_beacons[b];
        uint32_t colour = psk_band_colours[s_freqs[f].band];
        lv_label_set_text(s_call[f], bc->call);
        lv_obj_set_style_text_color(s_call[f], lv_color_hex(colour), 0);
        if (home) {
            double km, deg;
            dist_bearing(home_lat, home_lon, bc->lat, bc->lon, &km, &deg);
            lv_label_set_text_fmt(s_info[f], "%s   %d %s   %d\xC2\xB0", bc->where, settings_dist(km), settings_dist_unit(), (int)(deg + 0.5));
        } else {
            lv_label_set_text(s_info[f], bc->where);
        }

        int x, y;
        map_pos(bc->lat, bc->lon, &x, &y);
        lv_obj_set_size(s_dots[b], 12, 12);
        lv_obj_set_style_bg_color(s_dots[b], lv_color_hex(colour), 0);
        lv_obj_set_pos(s_dots[b], x - 6, y - 6);
        lv_label_set_text(s_dot_lbl[f], bc->call);
        lv_obj_set_style_text_color(s_dot_lbl[f], lv_color_hex(colour), 0);
        lv_obj_set_pos(s_dot_lbl[f], x > MAP_X + MAP_SW - 60 ? x - 58 : x + 8, y - 8);
    }
    for (int i = 0; i < 18; i++) {   // re-centre the small ones after resizing
        if (lv_obj_get_width(s_dots[i]) == 6) {
            int x, y;
            map_pos(s_beacons[i].lat, s_beacons[i].lon, &x, &y);
            lv_obj_set_pos(s_dots[i], x - 3, y - 3);
        }
    }
    lv_label_set_text_fmt(s_next, "Next change in %d s", (int)(10 - now % 10));
    lv_obj_invalidate(s_map);   // the clock page may have repainted the greyline
}

static void on_show(void)
{
    s_last = 0;
    update(NULL);
    s_timer = lv_timer_create(update, 250, NULL);
}

static void on_hide(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

static lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, const char *text)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, text);
    return l;
}

void page_beacons_build(void)
{
    lv_obj_t *scr = pages_add("beacons", "Beacons", on_show, on_hide);
    label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 12, "NCDXF / IARU beacons");
    label(scr, &lv_font_montserrat_14, COL_DIM, 16, 40,
          "Call in CW, then four 1 s dashes at 100 W, 10 W, 1 W, 0.1 W. Every 3 minutes on each band.");

    for (int f = 0; f < 5; f++) {
        int y = UI_SY(72) + f * UI_SY(70);
        lv_obj_t *sw = lv_obj_create(scr);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, 10, 10);
        lv_obj_set_pos(sw, 16, y + 6);
        lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(sw, lv_color_hex(psk_band_colours[s_freqs[f].band]), 0);
        char head[24];
        snprintf(head, sizeof(head), "%s   %s", s_freqs[f].name, s_freqs[f].freq);
        label(scr, &lv_font_montserrat_14, COL_DIM, 34, y, head);
        s_call[f] = label(scr, &lv_font_montserrat_30, COL_TEXT, UI_SX(150), y - 8, "");
        s_info[f] = label(scr, &lv_font_montserrat_14, COL_TEXT, 34, y + 30, "");
    }

    // The clock page's greyline map, shown at half size.
    s_map = lv_image_create(scr);
    lv_image_set_src(s_map, ui_map_image());
    lv_obj_set_size(s_map, MAP_SW, MAP_SH);
    lv_image_set_inner_align(s_map, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_pos(s_map, MAP_X, MAP_Y);

    for (int i = 0; i < 18; i++) {
        s_dots[i] = lv_obj_create(scr);
        lv_obj_remove_style_all(s_dots[i]);
        lv_obj_set_style_radius(s_dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s_dots[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_dots[i], 1, 0);
        lv_obj_set_style_border_color(s_dots[i], lv_color_hex(0x000000), 0);
        lv_obj_remove_flag(s_dots[i], LV_OBJ_FLAG_CLICKABLE);
    }
    for (int f = 0; f < 5; f++) {
        s_dot_lbl[f] = label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0, "");
        lv_obj_set_style_bg_color(s_dot_lbl[f], lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_dot_lbl[f], LV_OPA_60, 0);
        lv_obj_set_style_pad_hor(s_dot_lbl[f], 2, 0);
    }
    s_next = label(scr, &lv_font_montserrat_20, COL_TEXT, MAP_X, MAP_Y + MAP_SH + 16, "");
    label(scr, &lv_font_montserrat_14, COL_DIM, MAP_X, MAP_Y + MAP_SH + 48,
          "Distance and bearing are from your grid square.\nGrey dots: beacons waiting for their turn.");
}
