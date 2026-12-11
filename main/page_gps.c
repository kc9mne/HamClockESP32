// GPS status: fix, satellites, position and grid on the left with a signal-strength bar per
// satellite below; the greyline map with the GPS position on the right, and a sky plot (where each
// satellite is, seen from here) under it.

#include <math.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>

#include "display.h"
#include "gps.h"
#include "greyline.h"
#include "pages.h"
#include "settings.h"
#include "station.h"
#include "sun.h"
#include "timesrc.h"
#include "ui.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_GOOD 0x5CE06A
#define COL_WARN 0xFFD24A
#define COL_BAD  0xFF5A5A
#define COL_RING 0x2A3A55

static const uint32_t s_sys_colour[GPS_SYS_COUNT] = {
    0x5CD0FF,   // GPS
    0xFF6E6E,   // GLONASS
    0x5CE06A,   // Galileo
    0xFFD24A,   // BeiDou
    0xE040FB,   // QZSS
    0x8A96A8,   // other
};
static const char *s_sys_name[GPS_SYS_COUNT] = {"GPS", "GLONASS", "Galileo", "BeiDou", "QZSS", "Other"};

// Layout (5" numbers, spread over the bigger panel)
#define LEFT_X   16
#define LINE_Y   UI_SY(46)
#define LINE_H   UI_SY(25)
#define VAL_X    UI_SX(118)
#define MAP_SW   (MAP_W / 2)
#define MAP_SH   (MAP_H / 2)
#define MAP_X    (DISPLAY_W - 16 - MAP_SW)
#define MAP_Y    UI_SY(44)
#define SKY_R    UI_SY(92)
#define SKY_CX   (MAP_X + MAP_SW / 2 - UI_SX(70))
#define SKY_CY   (MAP_Y + MAP_SH + 20 + SKY_R)
#define BARS_X   LEFT_X
#define BARS_W   (MAP_X - 24 - LEFT_X)
#define BARS_Y   (LINE_Y + 9 * LINE_H + 10)
#define BARS_H   (DISPLAY_H - 30 - BARS_Y - 18)   // to just above the page dots, less the PRN row
#define MAX_BARS 24
#define MAX_DOTS 32   // sky-plot satellites drawn

enum { L_FIX, L_SATS, L_POS, L_GRID, L_ALT, L_HDOP, L_SPEED, L_TIME, L_CLOCK, L_COUNT };
static const char *s_captions[L_COUNT] = {"Fix", "Satellites", "Position", "Grid", "Altitude", "HDOP", "Speed", "GPS time", "Clock"};

static lv_obj_t *s_val[L_COUNT], *s_note, *s_map, *s_here, *s_here_lbl;
static lv_obj_t *s_scr, *s_dyn;   // s_dyn: the per-satellite objects, only while the page is shown
static lv_obj_t *s_dot[MAX_DOTS], *s_prn[MAX_DOTS];
static lv_obj_t *s_bar[MAX_BARS], *s_bar_lbl[MAX_BARS], *s_no_bars;
static lv_timer_t *s_timer;

static lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, const char *t)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, t);
    return l;
}

static lv_obj_t *blob(lv_obj_t *p, int size, uint32_t c)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *rect(lv_obj_t *p, int x, int y, int w, int h, uint32_t c)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void map_pos(double lat, double lon, int *x, int *y)
{
    int mx, my;
    greyline_project(lat, lon, &mx, &my);
    *x = MAP_X + mx * MAP_SW / MAP_W;
    *y = MAP_Y + my * MAP_SH / MAP_H;
}

static void fmt_coord(char *out, size_t n, double lat, double lon)
{
    snprintf(out, n, "%.4f\xC2\xB0 %c   %.4f\xC2\xB0 %c", fabs(lat), lat >= 0 ? 'N' : 'S', fabs(lon), lon >= 0 ? 'E' : 'W');
}

static void update(lv_timer_t *t)
{
    gps_status_t g;
    gps_status(&g);
    static gps_sat_t sats[GPS_MAX_SATS];
    int n = gps_sats(sats, GPS_MAX_SATS);
    int used = 0;
    for (int i = 0; i < n; i++) used += sats[i].used;

    char buf[64];
    if (!g.data) {
        lv_label_set_text(s_val[L_FIX], "No data");
        lv_obj_set_style_text_color(s_val[L_FIX], lv_color_hex(COL_BAD), 0);
        lv_label_set_text(s_note, "Nothing from the receiver: check the cable on the UART1 connector (and on the 5\", the DIP "
                                  "switch: set to 1), and that it sends NMEA at 9600 baud.");
    } else {
        const char *fix = !g.fix ? "No fix yet" : g.fix_type == 2 ? "2D fix" : g.fix_type == 3 || g.have_alt ? "3D fix" : "Fix";
        lv_label_set_text(s_val[L_FIX], fix);
        lv_obj_set_style_text_color(s_val[L_FIX], lv_color_hex(!g.fix ? COL_WARN : COL_GOOD), 0);
        lv_label_set_text(s_note, g.fix ? "" : "Searching: the receiver needs a clear view of the sky. A cold start can take a few minutes.");
    }

    if (n) snprintf(buf, sizeof(buf), "%d used, %d in view", g.fix ? (used ? used : g.sats) : 0, n);
    else snprintf(buf, sizeof(buf), g.data ? "%d used" : "-", g.sats);
    lv_label_set_text(s_val[L_SATS], buf);

    if (g.fix) {
        fmt_coord(buf, sizeof(buf), g.lat, g.lon);
        lv_label_set_text(s_val[L_POS], buf);
        char grid[7];
        latlon_to_maidenhead(g.lat, g.lon, grid);
        bool same = strncasecmp(grid, station_grid(), 4) == 0;
        lv_label_set_text_fmt(s_val[L_GRID], "%s%s", grid, same ? "" : "   (station grid differs)");
        if (g.have_alt) {
            if (settings_miles()) lv_label_set_text_fmt(s_val[L_ALT], "%d ft", (int)lroundf(g.alt_m * 3.28084f));
            else lv_label_set_text_fmt(s_val[L_ALT], "%d m", (int)lroundf(g.alt_m));
        } else {
            lv_label_set_text(s_val[L_ALT], "-");
        }
        if (settings_miles()) ui_label_printf(s_val[L_SPEED], "%.0f mph", g.speed_kmh / 1.609344f);
        else ui_label_printf(s_val[L_SPEED], "%.0f km/h", g.speed_kmh);
    } else {
        lv_label_set_text(s_val[L_POS], "-");
        lv_label_set_text(s_val[L_GRID], "-");
        lv_label_set_text(s_val[L_ALT], "-");
        lv_label_set_text(s_val[L_SPEED], "-");
    }
    if (g.hdop > 0) {
        const char *q = g.hdop <= 1 ? "excellent" : g.hdop <= 2 ? "good" : g.hdop <= 5 ? "fair" : "poor";
        ui_label_printf(s_val[L_HDOP], "%.1f  (%s)", g.hdop, q);
    } else {
        lv_label_set_text(s_val[L_HDOP], "-");
    }
    if (g.last_time && g.data) {
        struct tm tm;
        gmtime_r(&g.last_time, &tm);
        strftime(buf, sizeof(buf), "%H:%M:%S UTC  %d %b %Y", &tm);
        lv_label_set_text(s_val[L_TIME], buf);
    } else {
        lv_label_set_text(s_val[L_TIME], "-");
    }
    if (timesrc_get() == TIMESRC_GPS) lv_label_set_text(s_val[L_CLOCK], gps_time_ok() ? "set from GPS" : "GPS chosen, waiting for a fix");
    else lv_label_set_text(s_val[L_CLOCK], "from the internet (NTP)");

    // Map: the GPS position, or the station's grid (dimmed) without a fix.
    double lat, lon;
    bool have = g.fix;
    if (have) {
        lat = g.lat;
        lon = g.lon;
    } else {
        have = station_latlon(&lat, &lon);
    }
    if (have) {
        int x, y;
        map_pos(lat, lon, &x, &y);
        lv_obj_set_pos(s_here, x - 7, y - 7);
        lv_obj_set_style_bg_color(s_here, lv_color_hex(g.fix ? 0xFF3B3B : 0x667080), 0);
        lv_obj_remove_flag(s_here, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_here_lbl, g.fix ? "GPS" : "grid (no fix)");
        lv_obj_set_pos(s_here_lbl, x > MAP_X + MAP_SW - 100 ? x - 96 : x + 10, y - 9);
        lv_obj_remove_flag(s_here_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_here, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_here_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_invalidate(s_map);   // the clock page may have repainted the greyline

    // Sky plot: centre = overhead, rim = horizon, north up.
    if (!s_dyn) return;
    for (int i = 0; i < MAX_DOTS; i++) {
        bool show = i < n && sats[i].elev >= 0 && sats[i].az >= 0;
        if (!show) {
            lv_obj_add_flag(s_dot[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_prn[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const gps_sat_t *st = &sats[i];
        float r = SKY_R * (90 - st->elev) / 90.0f, a = st->az * (float)M_PI / 180.0f;
        int x = SKY_CX + (int)lroundf(r * sinf(a)), y = SKY_CY - (int)lroundf(r * cosf(a));
        uint32_t c = s_sys_colour[st->sys < GPS_SYS_COUNT ? st->sys : GPS_SYS_OTHER];
        lv_obj_set_pos(s_dot[i], x - 6, y - 6);
        lv_obj_set_style_bg_color(s_dot[i], lv_color_hex(c), 0);
        lv_obj_set_style_bg_opa(s_dot[i], st->used ? LV_OPA_COVER : st->snr > 0 ? LV_OPA_50 : LV_OPA_20, 0);
        lv_obj_set_style_border_color(s_dot[i], lv_color_hex(c), 0);
        lv_obj_remove_flag(s_dot[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(s_prn[i], "%d", st->prn);
        lv_obj_set_pos(s_prn[i], x + 7, y - 8);
        lv_obj_remove_flag(s_prn[i], LV_OBJ_FLAG_HIDDEN);
    }

    // Signal bars, strongest first, for the satellites being tracked.
    static gps_sat_t order[GPS_MAX_SATS];
    int m = 0;
    for (int i = 0; i < n; i++) if (sats[i].snr > 0) order[m++] = sats[i];
    for (int i = 1; i < m; i++) {
        gps_sat_t k = order[i];
        int j = i - 1;
        while (j >= 0 && (order[j].used < k.used || (order[j].used == k.used && order[j].snr < k.snr))) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = k;
    }
    int bars = m < MAX_BARS ? m : MAX_BARS;
    int slot = bars ? BARS_W / bars : BARS_W;
    if (slot > UI_SX(28)) slot = UI_SX(28);
    for (int i = 0; i < MAX_BARS; i++) {
        if (i >= bars) {
            lv_obj_add_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_bar_lbl[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const gps_sat_t *st = &order[i];
        int h = st->snr * BARS_H / 55;
        if (h > BARS_H) h = BARS_H;
        if (h < 2) h = 2;
        lv_obj_set_pos(s_bar[i], BARS_X + i * slot, BARS_Y + BARS_H - h);
        lv_obj_set_size(s_bar[i], slot - 3, h);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(s_sys_colour[st->sys < GPS_SYS_COUNT ? st->sys : GPS_SYS_OTHER]), 0);
        lv_obj_set_style_bg_opa(s_bar[i], st->used ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_remove_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(s_bar_lbl[i], "%d", st->prn);
        lv_obj_set_pos(s_bar_lbl[i], BARS_X + i * slot, BARS_Y + BARS_H + 2);
        lv_obj_set_width(s_bar_lbl[i], slot);
        lv_obj_remove_flag(s_bar_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (bars) lv_obj_add_flag(s_no_bars, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_no_bars, LV_OBJ_FLAG_HIDDEN);
}

// The sky-plot dots and signal bars are made when the page is shown and deleted when it's left,
// so the ~110 objects only take internal RAM while they're on screen.
static void build_dyn(void)
{
    s_dyn = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_dyn);
    lv_obj_set_size(s_dyn, DISPLAY_W, DISPLAY_H);
    lv_obj_remove_flag(s_dyn, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < MAX_BARS; i++) {
        s_bar[i] = rect(s_dyn, 0, 0, 1, 1, COL_DIM);
        lv_obj_add_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN);
        s_bar_lbl[i] = label(s_dyn, &lv_font_montserrat_14, COL_DIM, 0, 0, "");
        lv_label_set_long_mode(s_bar_lbl[i], LV_LABEL_LONG_CLIP);
        lv_obj_add_flag(s_bar_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < MAX_DOTS; i++) {
        s_dot[i] = blob(s_dyn, 12, COL_DIM);
        lv_obj_set_style_border_width(s_dot[i], 1, 0);
        lv_obj_add_flag(s_dot[i], LV_OBJ_FLAG_HIDDEN);
        s_prn[i] = label(s_dyn, &lv_font_montserrat_14, COL_TEXT, 0, 0, "");
        lv_obj_add_flag(s_prn[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_show(void)
{
    if (!s_dyn) build_dyn();
    update(NULL);
    s_timer = lv_timer_create(update, 1000, NULL);
}

static void on_hide(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_dyn) {
        lv_obj_delete_delayed(s_dyn, 400);   // after the slide-out
        s_dyn = NULL;
    }
}

void page_gps_build(void)
{
    lv_obj_t *scr = s_scr = pages_add("gps", "GPS", on_show, on_hide);
    label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 10, "GPS");

    for (int i = 0; i < L_COUNT; i++) {
        int y = LINE_Y + i * LINE_H;
        label(scr, &lv_font_montserrat_14, COL_DIM, LEFT_X, y + 3, s_captions[i]);
        s_val[i] = label(scr, i == L_FIX ? &lv_font_montserrat_20 : &lv_font_montserrat_14, COL_TEXT, VAL_X, i == L_FIX ? y - 1 : y + 3, "-");
        lv_obj_set_width(s_val[i], MAP_X - 16 - VAL_X);
        lv_label_set_long_mode(s_val[i], LV_LABEL_LONG_DOT);
    }
    // Hint beside the title (empty once there's a fix).
    s_note = label(scr, &lv_font_montserrat_14, COL_WARN, UI_SX(80), 15, "");
    lv_obj_set_width(s_note, DISPLAY_W - UI_SX(80) - 16);
    lv_label_set_long_mode(s_note, LV_LABEL_LONG_SCROLL_CIRCULAR);

    // Signal strength, one bar per tracked satellite (full colour = used in the fix).
    label(scr, &lv_font_montserrat_14, COL_DIM, BARS_X, BARS_Y - 18, "Signal (dB-Hz)");
    rect(scr, BARS_X, BARS_Y + BARS_H, BARS_W, 1, COL_RING);
    s_no_bars = label(scr, &lv_font_montserrat_14, COL_DIM, BARS_X, BARS_Y + BARS_H / 2 - 8, "No satellites tracked");

    // The clock page's greyline map at half size, with the position on it.
    s_map = lv_image_create(scr);
    lv_image_set_src(s_map, ui_map_image());
    lv_obj_set_size(s_map, MAP_SW, MAP_SH);
    lv_image_set_inner_align(s_map, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_pos(s_map, MAP_X, MAP_Y);
    s_here = blob(scr, 14, 0xFF3B3B);
    lv_obj_set_style_border_width(s_here, 2, 0);
    lv_obj_set_style_border_color(s_here, lv_color_hex(0xFFFFFF), 0);
    lv_obj_add_flag(s_here, LV_OBJ_FLAG_HIDDEN);
    s_here_lbl = label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0, "");
    lv_obj_set_style_bg_color(s_here_lbl, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_here_lbl, LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(s_here_lbl, 3, 0);
    lv_obj_add_flag(s_here_lbl, LV_OBJ_FLAG_HIDDEN);

    // Sky plot: rings at the horizon, 30 and 60 degrees, and compass points.
    for (int k = 3; k >= 1; k--) {
        int r = SKY_R * k / 3;
        lv_obj_t *ring = lv_obj_create(scr);
        lv_obj_remove_style_all(ring);
        lv_obj_set_size(ring, 2 * r, 2 * r);
        lv_obj_set_pos(ring, SKY_CX - r, SKY_CY - r);
        lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(ring, k == 3 ? 2 : 1, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(COL_RING), 0);
        if (k == 3) {
            lv_obj_set_style_bg_color(ring, lv_color_hex(0x101A2E), 0);
            lv_obj_set_style_bg_opa(ring, LV_OPA_COVER, 0);
        }
        lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    }
    rect(scr, SKY_CX - SKY_R, SKY_CY, 2 * SKY_R, 1, COL_RING);
    rect(scr, SKY_CX, SKY_CY - SKY_R, 1, 2 * SKY_R, COL_RING);
    label(scr, &lv_font_montserrat_14, COL_DIM, SKY_CX - 5, SKY_CY - SKY_R - 17, "N");
    label(scr, &lv_font_montserrat_14, COL_DIM, SKY_CX + SKY_R + 4, SKY_CY - 8, "E");
    label(scr, &lv_font_montserrat_14, COL_DIM, SKY_CX - 4, SKY_CY + SKY_R, "S");
    label(scr, &lv_font_montserrat_14, COL_DIM, SKY_CX - SKY_R - 16, SKY_CY - 8, "W");

    // Legend beside the sky plot: constellation colours, and what full / faded means.
    int lx = SKY_CX + SKY_R + UI_SX(30), ly = SKY_CY - SKY_R;
    for (int s = 0; s < GPS_SYS_COUNT - 1; s++) {
        lv_obj_t *d = blob(scr, 10, s_sys_colour[s]);
        lv_obj_set_pos(d, lx, ly + s * 22 + 4);
        label(scr, &lv_font_montserrat_14, COL_TEXT, lx + 16, ly + s * 22, s_sys_name[s]);
    }
    label(scr, &lv_font_montserrat_14, COL_DIM, lx, ly + 5 * 22 + 8, "Solid: used in fix\nFaded: in view");
}
