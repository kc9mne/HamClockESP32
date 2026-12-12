#include "ui.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "display.h"
#include "cty.h"
#include "dx.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"
#include "gps.h"
#include "greyline.h"
#include "icons.h"
#include "sat.h"
#include "lvgl.h"
#include "net.h"
#include "psk.h"
#include "nvs.h"
#include "pages.h"
#include "pota.h"
#include "settings.h"
#include "solar.h"
#include "station.h"
#include "sun.h"
#include "timesrc.h"
#include "wsjtx.h"
#include "battery.h"

static const char *TAG = "ui";

#define HEADER_H   (DISPLAY_H - MAP_H)   // above the map: 80 px on the 5", 88 on the 1024x600 panels
#define MAP_Y      HEADER_H
#define HY(y)      ((y) * HEADER_H / 80)   // a 5" header y position, spread over this header
#if DISPLAY_W > 800
#define FONT_CLOCK lv_font_montserrat_48
#else
#define FONT_CLOCK lv_font_montserrat_40
#endif
#define CLOCK_VALID_AFTER 1700000000     // anything earlier means the clock hasn't been set yet
#define SHOW_COLOUR_TEST  0              // 1 = red/green/blue bars for 4 s at start-up (colour order confirmed OK)

#define COL_BG      0x0B1220
#define COL_TEXT    0xF2F5FA
#define COL_DIM     0x8A96A8
#define COL_UTC     0x5CD0FF
#define COL_LOCAL   0xFFB547

static uint16_t *s_map_px;
static lv_image_dsc_t s_map_dsc;
static lv_obj_t *s_map_img, *s_sun, *s_de, *s_de_label;
static lv_obj_t *s_utc_title, *s_utc_time, *s_loc_title, *s_loc_time;
static lv_obj_t *s_call, *s_grid_info, *s_status, *s_wsjtx_badge, *s_wsjtx_lbl, *s_batt;
static lv_obj_t *s_wifi_icon, *s_time_icon;   // tap: Wi-Fi networks / switch NTP <-> GPS
static lv_obj_t *s_info_sun, *s_info_moon, *s_info_iss;   // header info column
static lv_obj_t *s_moon_icon;                              // shows the current phase
static lv_obj_t *s_test_layer;

// Space-weather strip along the bottom of the map (over Antarctica, the least useful map area).
#define STRIP_H 30
#define COL_GOOD 0x5CE06A
#define COL_WARN 0xFFD24A
#define COL_BAD  0xFF5A5A
enum { SW_SFI, SW_KP, SW_A, SW_XRAY, SW_WIND, SW_BT, SW_BZ, SW_COUNT };
static lv_obj_t *s_sw_val[SW_COUNT];
static lv_obj_t *s_sw_age;
static uint32_t s_sw_gen = UINT32_MAX;

// N0NBH band-conditions panel, over the open South Pacific just above the strip.
#define BANDS_W   178
#define BANDS_ROW 22
#define BANDS_H   (24 + SOLAR_BANDS * BANDS_ROW + 4)
static lv_obj_t *s_band_day[SOLAR_BANDS], *s_band_night[SOLAR_BANDS];
static lv_obj_t *s_band_day_hdr, *s_band_night_hdr, *s_band_src;
#define BANDS_FRESH_S (3 * 3600)   // N0NBH updates hourly; older than this, fall back to the estimate
static int s_band_mode = -1;       // 0 = none, 1 = N0NBH, 2 = live estimate, 3 = cached estimate
static int s_band_daytime = -1;

// PSKReporter panel, over the southern Indian Ocean.
#define PSK_W     178
#define PSK_ROWS  4
#define PSK_H     (24 + PSK_ROWS * BANDS_ROW + 24)
#define PSK_MAP_MIN_S 15            // don't repaint the map for new spots more often than this
static psk_spot_t *s_psk_spots;     // PSRAM scratch copy, PSK_MAX_SPOTS entries
static uint32_t s_psk_drawn_gen = UINT32_MAX, s_psk_panel_gen = UINT32_MAX;
static int s_psk_was_connected = -1;
static lv_obj_t *s_psk_hdr, *s_psk_swatch[PSK_ROWS], *s_psk_band[PSK_ROWS], *s_psk_tx[PSK_ROWS], *s_psk_rx[PSK_ROWS];
static lv_obj_t *s_psk_dx;

static double s_de_lat, s_de_lon;
static bool s_de_valid;
static uint32_t s_station_gen = UINT32_MAX;

// ISS overlay: live position, ground track (15 min back, 90 min ahead) and footprint.
#define ISS_TRACK_BACK_S   (15 * 60)
#define ISS_TRACK_AHEAD_S  (90 * 60)
#define ISS_TRACK_STEP_S   30
#define ISS_MAP_EVERY_S    15     // repaint cadence while the overlay is on (footprint keeps up)
static bool s_iss_on;

// Map layers the user can switch on and off (buttons along the top-right of the map).
static bool s_psk_on = true, s_dx_on = true, s_pota_on = true;   // s_psk_on: PSK dots on the map

// The PSK button cycles: dots on the map + summary box -> map only -> box only -> off.
enum { PSK_VIEW_ALL, PSK_VIEW_MAP, PSK_VIEW_BOX, PSK_VIEW_OFF, PSK_VIEW_COUNT };
static int s_psk_view = PSK_VIEW_ALL;
static lv_obj_t *s_psk_panel, *s_psk_btn, *s_psk_btn_label;

// POTA layer: triangles for active parks, labels on the newest few.
#define POTA_LABELS 4
#define POTA_STALE_S (15 * 60)     // hide the layer if the feed hasn't refreshed for this long
static pota_spot_t *s_pota_spots;
static uint32_t s_pota_drawn_gen = UINT32_MAX;
static lv_obj_t *s_pota_lbl[POTA_LABELS];

// DX cluster layer: squares for every spot, callsign labels on the newest few.
#define DX_LABELS 6
static dx_spot_t *s_dx_spots;      // PSRAM scratch copy
static uint32_t s_dx_drawn_gen = UINT32_MAX;
static lv_obj_t *s_dx_lbl[DX_LABELS];
static uint32_t s_sat_seen_gen = UINT32_MAX;
static lv_obj_t *s_sat_dot[SAT_MAX_SEL], *s_sat_lbl[SAT_MAX_SEL];   // markers for selected satellites

// Station editor (tap the callsign)
static lv_obj_t *s_edit_layer, *s_ta_call, *s_ta_grid, *s_edit_err, *s_kb;
static time_t s_last_second, s_last_map;
static bool s_map_had_sun;

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int x, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *make_dot(lv_obj_t *parent, int size, uint32_t fill, uint32_t border)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(fill), 0);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(border), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void place_on_map(lv_obj_t *o, double lat, double lon)
{
    int x, y;
    greyline_project(lat, lon, &x, &y);
    lv_obj_set_pos(o, x - lv_obj_get_width(o) / 2, MAP_Y + y - lv_obj_get_height(o) / 2);
}

static inline uint16_t to565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c & 0xFF) >> 3));
}

// PSKReporter spot marker painted straight into the map image: a filled dot for stations that
// heard us, a ring for stations we heard. Both get a dark edge so they read on any background.
static void paint_spot(const psk_spot_t *sp)
{
    int cx, cy;
    greyline_project(sp->lat, sp->lon, &cx, &cy);
    uint16_t fg = to565(psk_band_colours[sp->band]), edge = 0x0000;
    for (int dy = -4; dy <= 4; dy++) {
        int y = cy + dy;
        if (y < 0 || y >= MAP_H) {
            continue;
        }
        for (int dx = -4; dx <= 4; dx++) {
            int d2 = dx * dx + dy * dy, x = (cx + dx + MAP_W) % MAP_W;
            uint16_t *px = &s_map_px[y * MAP_W + x];
            if (sp->heard_me) {
                if (d2 <= 8) *px = fg;
                else if (d2 <= 16) *px = edge;
            } else {
                if (d2 >= 5 && d2 <= 10) *px = fg;
                else if ((d2 >= 3 && d2 < 5) || (d2 > 10 && d2 <= 16)) *px = edge;
            }
        }
    }
}

static inline void paint_px(int x, int y, uint16_t c)
{
    if (y < 0 || y >= MAP_H) return;
    x = ((x % MAP_W) + MAP_W) % MAP_W;
    s_map_px[y * MAP_W + x] = c;
}

// 2-px-thick Bresenham line.
static void paint_line(int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        paint_px(x0, y0, c);
        paint_px(x0, y0 + 1, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void paint_sat_track(int idx, time_t now)
{
    const uint16_t past = to565(0x9AA4B0), ahead = to565(0xFFE14D), foot = to565(0xCFE6FF);
    double lat, lon, alt;
    int px = 0, py = 0;
    bool have_prev = false;
    for (time_t t = now - ISS_TRACK_BACK_S; t <= now + ISS_TRACK_AHEAD_S; t += ISS_TRACK_STEP_S) {
        if (!sat_position(idx, t, &lat, &lon, &alt)) return;
        int x, y;
        greyline_project(lat, lon, &x, &y);
        // Skip the segment that wraps from one edge of the map to the other.
        if (have_prev && abs(x - px) < MAP_W / 2) {
            paint_line(px, py, x, y, t <= now ? past : ahead);
        }
        px = x; py = y; have_prev = true;
    }

    // Footprint: everywhere the satellite is above the horizon, a small circle on the sphere.
    if (!sat_position(idx, now, &lat, &lon, &alt)) return;
    const double r = M_PI / 180.0, re = 6371.0;
    double rho = acos(re / (re + alt));
    double la1 = lat * r, lo1 = lon * r;
    for (int b = 0; b < 360; b += 3) {
        double th = b * r;
        double la2 = asin(sin(la1) * cos(rho) + cos(la1) * sin(rho) * cos(th));
        double lo2 = lo1 + atan2(sin(th) * sin(rho) * cos(la1), cos(rho) - sin(la1) * sin(la2));
        double lon2 = fmod(lo2 / r + 540.0, 360.0) - 180.0;
        int x, y;
        greyline_project(la2 / r, lon2, &x, &y);
        paint_px(x, y, foot); paint_px(x + 1, y, foot); paint_px(x, y + 1, foot); paint_px(x + 1, y + 1, foot);
    }
}

static void paint_dx(const dx_spot_t *sp)
{
    int cx, cy;
    greyline_project(sp->lat, sp->lon, &cx, &cy);
    uint16_t fg = to565(psk_band_colours[sp->band]);
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            bool edge = abs(dx) == 4 || abs(dy) == 4;
            paint_px(cx + dx, cy + dy, edge ? 0x0000 : fg);
        }
    }
}

// Park marker: an upward triangle (a tree, roughly), band-coloured with a dark outline.
// Drawn as a larger black triangle with the coloured one on top.
static void paint_triangle(int cx, int cy, int rows, int top, uint16_t c)
{
    for (int r = 0; r < rows; r++) {
        int half = r / 2;
        for (int dx = -half; dx <= half; dx++) paint_px(cx + dx, cy + top + r, c);
    }
}

static void paint_pota(const pota_spot_t *sp)
{
    int cx, cy;
    greyline_project(sp->lat, sp->lon, &cx, &cy);
    paint_triangle(cx, cy, 11, -6, 0x0000);                                 // outline, 11 rows
    paint_triangle(cx, cy, 9, -5, to565(psk_band_colours[sp->band]));      // fill, 9 rows
}

static void place_pota_labels(int n)
{
    for (int i = 0; i < POTA_LABELS; i++) {
        if (!s_pota_on || i >= n) {
            lv_obj_add_flag(s_pota_lbl[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const pota_spot_t *sp = &s_pota_spots[i];
        int x, y;
        greyline_project(sp->lat, sp->lon, &x, &y);
        lv_label_set_text(s_pota_lbl[i], sp->call);
        lv_obj_set_style_text_color(s_pota_lbl[i], lv_color_hex(psk_band_colours[sp->band]), 0);
        lv_obj_set_pos(s_pota_lbl[i], x > MAP_W - 80 ? x - 70 : x + 8, MAP_Y + y - 2);
        lv_obj_remove_flag(s_pota_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }
}

// Labels for the newest spots. LVGL labels rather than painted text so they stay crisp.
static void place_dx_labels(int n)
{
    for (int i = 0; i < DX_LABELS; i++) {
        if (!s_dx_on || i >= n) {
            lv_obj_add_flag(s_dx_lbl[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const dx_spot_t *sp = &s_dx_spots[i];
        int x, y;
        greyline_project(sp->lat, sp->lon, &x, &y);
        lv_label_set_text(s_dx_lbl[i], sp->call);
        lv_obj_set_style_text_color(s_dx_lbl[i], lv_color_hex(psk_band_colours[sp->band]), 0);
        lv_obj_set_pos(s_dx_lbl[i], x > MAP_W - 80 ? x - 70 : x + 7, MAP_Y + y - 7);
        lv_obj_remove_flag(s_dx_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }
}

// ---------------- DX point ----------------
// Tap the map to set a far-end point (a DX or POTA spot under the finger snaps to that station).
// The map shows the great-circle paths to it and a panel gives bearings, distances and its
// sunrise/sunset. Kept across restarts.

#define DXP_W      150
#define DXP_ROWS   5
#define DXP_H      (8 + DXP_ROWS * 20)
#define DXP_SNAP_PX 14
#define COL_DXP    0xFF6EC7

typedef struct {
    float lat, lon;
    char call[14];   // the spot it snapped to, or "" for a plain map point
} dxp_saved_t;

static bool s_dxp_on;
static dxp_saved_t s_dxp;
static lv_obj_t *s_dxp_dot, *s_dxp_tag, *s_dxp_panel, *s_dxp_line[DXP_ROWS];
static int s_ndx_shown, s_npota_shown;   // how many spots the current map shows (for snapping)

// Initial bearing (degrees from north) and angular distance (radians) from DE to the DX point.
static void dxp_geometry(double *brg_deg, double *dist_rad)
{
    const double r = M_PI / 180.0;
    double p1 = s_de_lat * r, p2 = s_dxp.lat * r, dl = (s_dxp.lon - s_de_lon) * r;
    double c = sin(p1) * sin(p2) + cos(p1) * cos(p2) * cos(dl);
    *dist_rad = acos(c > 1 ? 1 : c < -1 ? -1 : c);
    double b = atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)) / r;
    *brg_deg = fmod(b + 360.0, 360.0);
}

// Paints the great circle leaving DE on a bearing, for an angular distance.
static void paint_gc(double brg_deg, double dist_rad, uint16_t c, bool dashed)
{
    const double r = M_PI / 180.0, step = 0.5 * r;
    double p1 = s_de_lat * r, l1 = s_de_lon * r, th = brg_deg * r;
    int px = 0, py = 0, i = 0;
    bool have = false;
    for (double s = 0;; s += step, i++) {
        if (s > dist_rad) s = dist_rad;
        double p2 = asin(sin(p1) * cos(s) + cos(p1) * sin(s) * cos(th));
        double l2 = l1 + atan2(sin(th) * sin(s) * cos(p1), cos(s) - sin(p1) * sin(p2));
        int x, y;
        greyline_project(p2 / r, fmod(l2 / r + 540.0, 360.0) - 180.0, &x, &y);
        // Skip the hop across the map's edge; dashes are 3 steps on, 3 off.
        if (have && abs(x - px) < MAP_W / 2 && (!dashed || (i / 3) % 2 == 0)) paint_line(px, py, x, y, c);
        px = x; py = y; have = true;
        if (s >= dist_rad) break;
    }
}

static void paint_dx_point(void)
{
    if (!s_dxp_on || !s_de_valid) return;
    double brg, d;
    dxp_geometry(&brg, &d);
    paint_gc(fmod(brg + 180.0, 360.0), 2 * M_PI - d, to565(0xB0A0B8), true);   // long path
    paint_gc(brg, d, to565(COL_DXP), false);                                    // short path
}

static void dxp_save(void)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    if (s_dxp_on) nvs_set_blob(h, "dxp", &s_dxp, sizeof(s_dxp));
    else nvs_erase_key(h, "dxp");
    nvs_commit(h);
    nvs_close(h);
}

static void dxp_update(time_t now)
{
    if (!s_dxp_on || !s_de_valid) {
        lv_obj_add_flag(s_dxp_panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dxp_dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_dxp_tag, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    char grid[7];
    latlon_to_maidenhead(s_dxp.lat, s_dxp.lon, grid);
    const char *name = s_dxp.call[0] ? s_dxp.call : grid;

    place_on_map(s_dxp_dot, s_dxp.lat, s_dxp.lon);
    int x, y;
    greyline_project(s_dxp.lat, s_dxp.lon, &x, &y);
    lv_label_set_text(s_dxp_tag, name);
    lv_obj_set_pos(s_dxp_tag, x > MAP_W - 90 ? x - 80 : x + 9, MAP_Y + y - 8);

    lv_label_set_text_fmt(s_dxp_line[0], "DX  %s", name);
    cty_result_t loc;
    if (s_dxp.call[0] && cty_lookup(s_dxp.call, &loc)) {
        lv_label_set_text_fmt(s_dxp_line[1], "%s  %s", grid, loc.entity->name);
    } else {
        ui_label_printf(s_dxp_line[1], "%.1f%c %.1f%c", fabs(s_dxp.lat), s_dxp.lat >= 0 ? 'N' : 'S',
                              fabs(s_dxp.lon), s_dxp.lon >= 0 ? 'E' : 'W');
    }
    double brg, d;
    dxp_geometry(&brg, &d);
    const char *u = settings_dist_unit();
    lv_label_set_text_fmt(s_dxp_line[2], "SP  %3d\xC2\xB0  %d %s", (int)(brg + 0.5) % 360, settings_dist(d * 6371.0), u);
    lv_label_set_text_fmt(s_dxp_line[3], "LP  %3d\xC2\xB0  %d %s", (int)(brg + 180.5) % 360,
                          settings_dist((2 * M_PI - d) * 6371.0), u);
    time_t rise, set;
    if (now > CLOCK_VALID_AFTER && sun_rise_set(now, s_dxp.lat, s_dxp.lon, &rise, &set)) {
        struct tm a, b;
        gmtime_r(&rise, &a);
        gmtime_r(&set, &b);
        lv_label_set_text_fmt(s_dxp_line[4], LV_SYMBOL_UP " %02d%02dZ   " LV_SYMBOL_DOWN " %02d%02dZ", a.tm_hour,
                              a.tm_min, b.tm_hour, b.tm_min);
    } else {
        lv_label_set_text(s_dxp_line[4], now > CLOCK_VALID_AFTER ? "no sunrise/set today" : "");
    }
    lv_obj_remove_flag(s_dxp_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_dxp_dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_dxp_tag, LV_OBJ_FLAG_HIDDEN);
}

static void on_map_tap(lv_event_t *e)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    int mx = p.x - DISPLAY_X0, my = p.y - DISPLAY_Y0 - MAP_Y;   // panel -> UI coordinates
    if (mx < 0 || mx >= MAP_W || my < 0 || my >= MAP_H) return;

    // Nearest DX or POTA spot on the map, if one is close enough to be what was meant.
    int best = DXP_SNAP_PX * DXP_SNAP_PX + 1;
    s_dxp.call[0] = 0;
    s_dxp.lat = 90.0 - (my + 0.5) * 180.0 / MAP_H;
    s_dxp.lon = (mx + 0.5) * 360.0 / MAP_W - 180.0;
    for (int i = 0; s_dx_on && i < s_ndx_shown; i++) {
        int x, y;
        greyline_project(s_dx_spots[i].lat, s_dx_spots[i].lon, &x, &y);
        int d2 = (x - mx) * (x - mx) + (y - my) * (y - my);
        if (d2 < best) {
            best = d2;
            s_dxp.lat = s_dx_spots[i].lat;
            s_dxp.lon = s_dx_spots[i].lon;
            strlcpy(s_dxp.call, s_dx_spots[i].call, sizeof(s_dxp.call));
        }
    }
    for (int i = 0; s_pota_on && i < s_npota_shown; i++) {
        int x, y;
        greyline_project(s_pota_spots[i].lat, s_pota_spots[i].lon, &x, &y);
        int d2 = (x - mx) * (x - mx) + (y - my) * (y - my);
        if (d2 < best) {
            best = d2;
            s_dxp.lat = s_pota_spots[i].lat;
            s_dxp.lon = s_pota_spots[i].lon;
            strlcpy(s_dxp.call, s_pota_spots[i].call, sizeof(s_dxp.call));
        }
    }
    s_dxp_on = true;
    dxp_save();
    dxp_update(time(NULL));
    s_last_map = 0;   // repaint with the paths on the next tick
}

static void on_dxp_clear(lv_event_t *e)
{
    s_dxp_on = false;
    dxp_save();
    dxp_update(time(NULL));
    s_last_map = 0;
}

static void build_dxp(lv_obj_t *scr)
{
    nvs_handle_t h;
    size_t len = sizeof(s_dxp);
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        s_dxp_on = nvs_get_blob(h, "dxp", &s_dxp, &len) == ESP_OK && len == sizeof(s_dxp);
        nvs_close(h);
    }
    s_dxp.call[sizeof(s_dxp.call) - 1] = 0;

    lv_obj_add_flag(s_map_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_map_img, on_map_tap, LV_EVENT_CLICKED, NULL);

    s_dxp_dot = make_dot(scr, 10, COL_DXP, 0xFFFFFF);
    s_dxp_tag = make_label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0);
    lv_obj_set_style_bg_color(s_dxp_tag, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_dxp_tag, LV_OPA_50, 0);
    lv_obj_set_style_pad_hor(s_dxp_tag, 3, 0);

    // Bottom right, over the Indian Ocean, level with the other panels.
    lv_obj_t *p = s_dxp_panel = lv_obj_create(scr);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, DXP_W, DXP_H);
    lv_obj_set_pos(p, DISPLAY_W - DXP_W - 6, DISPLAY_H - STRIP_H - DXP_H - 6);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_60, 0);
    lv_obj_set_style_radius(p, 6, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);   // so taps on it don't move the point
    for (int i = 0; i < DXP_ROWS; i++) {
        s_dxp_line[i] = make_label(p, &lv_font_montserrat_14, i == 0 ? COL_DXP : i == 1 ? COL_DIM : COL_TEXT, 8, 5 + i * 20);
        lv_obj_set_width(s_dxp_line[i], i == 0 ? DXP_W - 40 : DXP_W - 12);
        lv_label_set_long_mode(s_dxp_line[i], LV_LABEL_LONG_CLIP);
    }
    // Close: a generous tap area in the top-right corner.
    lv_obj_t *x = lv_obj_create(p);
    lv_obj_remove_style_all(x);
    lv_obj_set_size(x, 40, 30);
    lv_obj_set_pos(x, DXP_W - 40, 0);
    lv_obj_add_flag(x, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(x, lv_color_hex(0x203048), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(x, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_radius(x, 6, 0);
    lv_obj_add_event_cb(x, on_dxp_clear, LV_EVENT_CLICKED, NULL);
    lv_obj_t *xl = make_label(x, &lv_font_montserrat_14, COL_DIM, 0, 0);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_center(xl);
}

static void update_map(time_t now, bool valid)
{
    sun_pos_t sp = {0};
    if (valid) {
        sun_position(now, &sp);
    }
    greyline_render(s_map_px, valid, sp.declination_deg, sp.subsolar_lon_deg);
    if (s_psk_on) {
        int n = psk_get_spots(s_psk_spots, PSK_MAX_SPOTS);
        for (int pass = 0; pass < 2; pass++) {          // "I heard" rings first, "heard me" dots on top
            for (int i = 0; i < n; i++) {
                if (s_psk_spots[i].heard_me == pass) {
                    paint_spot(&s_psk_spots[i]);
                }
            }
        }
    }
    s_psk_drawn_gen = psk_generation();
    int ndx = 0;
    if (s_dx_on) {
        ndx = dx_get_spots(s_dx_spots, DX_MAX_SPOTS);
        for (int i = ndx - 1; i >= 0; i--) {            // oldest first, so the newest end up on top
            paint_dx(&s_dx_spots[i]);
        }
    }
    s_dx_drawn_gen = dx_generation();
    place_dx_labels(ndx);
    int npota = 0;
    if (s_pota_on && pota_updated() && now - pota_updated() < POTA_STALE_S) {
        npota = pota_get_spots(s_pota_spots, POTA_MAX_SPOTS);
        for (int i = npota - 1; i >= 0; i--) {
            paint_pota(&s_pota_spots[i]);
        }
    }
    s_pota_drawn_gen = pota_generation();
    place_pota_labels(npota);
    s_ndx_shown = ndx;
    s_npota_shown = npota;
    paint_dx_point();
    int feat = sat_featured();
    if (s_iss_on && valid && feat >= 0) {
        paint_sat_track(feat, now);
    }
    lv_image_cache_drop(&s_map_dsc);
    lv_obj_invalidate(s_map_img);

    if (valid) {
        lv_obj_remove_flag(s_sun, LV_OBJ_FLAG_HIDDEN);
        place_on_map(s_sun, sp.declination_deg, sp.subsolar_lon_deg);
    } else {
        lv_obj_add_flag(s_sun, LV_OBJ_FLAG_HIDDEN);
    }
    s_map_had_sun = valid;
    s_last_map = now;
}

static void fmt_hm(char *buf, size_t n, time_t t) { settings_fmt_hm(buf, n, t); }

// The header info lines scroll when they don't fit, and LVGL restarts the scroll whenever a
// label's text is set, so only touch them when the text actually changes.
static void set_info(lv_obj_t *l, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (strcmp(lv_label_get_text(l), buf) != 0) lv_label_set_text(l, buf);
}

static void update_iss_line(time_t now)
{
    sat_info_t info;
    int feat = sat_featured();
    if (feat < 0 || !sat_info(feat, &info)) {
        set_info(s_info_iss, "%s", sat_count() ? "SAT  pick one on the Satellites page" : "SAT  waiting for orbit data");
        lv_obj_set_style_text_color(s_info_iss, lv_color_hex(COL_DIM), 0);
        return;
    }
    const sat_pass_t *ps = &info.pass;
    if (info.have_pass && now >= ps->los) sat_recompute();   // that pass is over; find the next
    if (!info.have_pass) {
        set_info(s_info_iss, "%s  no pass over 10\xC2\xB0 today", info.name);
        lv_obj_set_style_text_color(s_info_iss, lv_color_hex(COL_DIM), 0);
        return;
    }
    char hm[8];
    if (now >= ps->aos && now < ps->los) {
        fmt_hm(hm, sizeof(hm), ps->los);
        set_info(s_info_iss, "%s  UP  %d\xC2\xB0  til %s", info.name, (int)(ps->max_el + 0.5f), hm);
        lv_obj_set_style_text_color(s_info_iss, lv_color_hex(COL_GOOD), 0);
        return;
    }
    long mins = (long)(ps->aos - now + 59) / 60;
    fmt_hm(hm, sizeof(hm), ps->aos);
    if (mins < 60) {
        set_info(s_info_iss, "%s  %s  %d\xC2\xB0  in %ldm", info.name, hm, (int)(ps->max_el + 0.5f), mins);
    } else {
        set_info(s_info_iss, "%s  %s  %d\xC2\xB0  in %ldh%02ldm", info.name, hm, (int)(ps->max_el + 0.5f),
                              mins / 60, mins % 60);
    }
    lv_obj_set_style_text_color(s_info_iss, lv_color_hex(mins <= 15 ? COL_WARN : COL_TEXT), 0);
}

static void update_header(time_t now, bool valid)
{
    char buf[64];
    if (!valid) {
        lv_label_set_text(s_utc_title, "UTC");
        lv_label_set_text(s_utc_time, "--:--:--");
        lv_label_set_text(s_loc_title, LOCAL_TZ_LABEL);
        lv_label_set_text(s_loc_time, "--:--:--");
        set_info(s_info_sun, "--");
        set_info(s_info_moon, "--");
        set_info(s_info_iss, "ISS  --");
    } else {
        struct tm utc, loc;
        gmtime_r(&now, &utc);
        localtime_r(&now, &loc);
        strftime(buf, sizeof(buf), "UTC   %a %d %b %Y", &utc);
        lv_label_set_text(s_utc_title, buf);
        strftime(buf, sizeof(buf), "%H:%M:%S", &utc);
        lv_label_set_text(s_utc_time, buf);
        // 12-hour mode: the big digits stay the same width and AM/PM goes in the title line.
        bool h12 = settings_12h();
        strftime(buf, sizeof(buf), h12 ? LOCAL_TZ_LABEL " (%Z)   %p   %a %d %b" : LOCAL_TZ_LABEL " (%Z)   %a %d %b", &loc);
        lv_label_set_text(s_loc_title, buf);
        strftime(buf, sizeof(buf), h12 ? "%I:%M:%S" : "%H:%M:%S", &loc);
        lv_label_set_text(s_loc_time, buf);

        time_t rise, set;
        if (s_de_valid && sun_rise_set(now, s_de_lat, s_de_lon, &rise, &set)) {
            char r[8], st[8];
            fmt_hm(r, sizeof(r), rise);
            fmt_hm(st, sizeof(st), set);
            set_info(s_info_sun, LV_SYMBOL_UP " %s     " LV_SYMBOL_DOWN " %s", r, st);
        } else {
            set_info(s_info_sun, "no rise/set today");
        }

        double illum, age;
        const char *phase;
        moon_phase(now, &illum, &age, &phase);
        set_info(s_info_moon, "%d%%   %s", (int)(illum * 100.0 + 0.5), phase);
        int idx = (int)(age / 29.530588853 * ICON_MOON_PHASES + 0.5) % ICON_MOON_PHASES;
        lv_image_set_src(s_moon_icon, icon_moon_phases[idx]);

        update_iss_line(now);
    }

    // Wi-Fi icon colour: green connected, yellow trying, red nothing configured.
    net_state_t ns = net_state();
    lv_obj_set_style_text_color(s_wifi_icon, lv_color_hex(ns == NET_CONNECTED ? COL_GOOD : ns == NET_CONNECTING ? COL_WARN : COL_BAD), 0);

    // Time icon: cloud for NTP, satellite for GPS; green once that source has set the clock.
    bool gps = timesrc_get() == TIMESRC_GPS;
    lv_image_set_src(s_time_icon, gps ? &icon_satellite : &icon_cloud);
    lv_obj_set_style_image_recolor(s_time_icon, lv_color_hex(timesrc_clock_ok() ? COL_GOOD : COL_WARN), 0);
    if (gps) {
        gps_status_t g;
        gps_status(&g);
        if (!g.data) lv_label_set_text(s_status, "GPS: no data");
        else if (!g.fix) lv_label_set_text_fmt(s_status, "GPS: no fix (%d)", g.sats);
        else lv_label_set_text_fmt(s_status, "GPS: %d sats", g.sats);
    } else {
        lv_label_set_text(s_status, timesrc_clock_ok() ? "NTP" : "NTP: waiting");
    }

    // Battery: icon (and % on the wider panels) at the top right, only with a cell connected.
    battery_t b = battery_get();
    if (b.present) {
        const char *sym = b.charging ? LV_SYMBOL_CHARGE : b.full ? LV_SYMBOL_BATTERY_FULL : b.percent >= 85 ? LV_SYMBOL_BATTERY_FULL : b.percent >= 60 ? LV_SYMBOL_BATTERY_3
                        : b.percent >= 35 ? LV_SYMBOL_BATTERY_2 : b.percent >= 12 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
        uint32_t c = b.charging ? COL_UTC : b.full || b.percent >= 35 ? COL_GOOD : b.percent >= 15 ? COL_WARN : COL_BAD;
#if DISPLAY_W > 800
        lv_label_set_text_fmt(s_batt, "%s %d%%", sym, b.percent);
#else
        lv_label_set_text(s_batt, sym);
#endif
        lv_obj_set_style_text_color(s_batt, lv_color_hex(c), 0);
        lv_obj_remove_flag(s_batt, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_batt, LV_OBJ_FLAG_HIDDEN);
    }

    // WSJT-X badge: its mode while it's running, red while it transmits.
    wsjtx_status_t w;
    wsjtx_status(&w);
    if (w.alive) {
        lv_label_set_text(s_wsjtx_lbl, w.transmitting ? "TX" : w.mode[0] ? w.mode : "WSJT");
        lv_obj_set_style_bg_color(s_wsjtx_badge, lv_color_hex(w.transmitting ? 0xC62828 : 0x2E7D32), 0);
        lv_obj_remove_flag(s_wsjtx_badge, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_wsjtx_badge, LV_OBJ_FLAG_HIDDEN);
    }
}

static void open_wsjtx_page(lv_event_t *e)
{
    pages_show(page_wsjtx_screen());
}

static void build_strip(lv_obj_t *scr)
{
    static const char *captions[SW_COUNT] = {"SFI", "Kp", "A", "X-ray", "Wind", "Bt", "Bz"};
    lv_obj_t *strip = lv_obj_create(scr);
    lv_obj_remove_style_all(strip);
    lv_obj_set_size(strip, DISPLAY_W, STRIP_H);
    lv_obj_set_pos(strip, 0, DISPLAY_H - STRIP_H);
    lv_obj_set_style_bg_color(strip, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(strip, LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(strip, 10, 0);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(strip, 6, 0);
    lv_obj_remove_flag(strip, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    for (int i = 0; i < SW_COUNT; i++) {
        lv_obj_t *cap = lv_label_create(strip);
        lv_obj_set_style_text_font(cap, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(cap, lv_color_hex(COL_DIM), 0);
        lv_label_set_text(cap, captions[i]);
        if (i) {
            lv_obj_set_style_margin_left(cap, 12, 0);
        }
        s_sw_val[i] = lv_label_create(strip);
        lv_obj_set_style_text_font(s_sw_val[i], &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(s_sw_val[i], lv_color_hex(COL_TEXT), 0);
        lv_label_set_text(s_sw_val[i], "--");
    }
    s_sw_age = lv_label_create(strip);
    lv_obj_set_style_text_font(s_sw_age, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_sw_age, lv_color_hex(COL_DIM), 0);
    lv_obj_set_flex_grow(s_sw_age, 1);
    lv_obj_set_style_text_align(s_sw_age, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(s_sw_age, "NOAA: waiting");
}

static void build_bands(lv_obj_t *scr)
{
    static const char *labels[SOLAR_BANDS] = {"80-40m", "30-20m", "17-15m", "12-10m"};
    lv_obj_t *p = lv_obj_create(scr);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, BANDS_W, BANDS_H);
    lv_obj_set_pos(p, 6, DISPLAY_H - STRIP_H - BANDS_H - 6);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_60, 0);
    lv_obj_set_style_radius(p, 6, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_band_src = make_label(p, &lv_font_montserrat_14, COL_DIM, 8, 5);
    lv_label_set_text(s_band_src, "Bands");
    s_band_day_hdr = make_label(p, &lv_font_montserrat_14, COL_DIM, 70, 5);
    lv_label_set_text(s_band_day_hdr, "Day");
    s_band_night_hdr = make_label(p, &lv_font_montserrat_14, COL_DIM, 122, 5);
    lv_label_set_text(s_band_night_hdr, "Night");

    for (int i = 0; i < SOLAR_BANDS; i++) {
        int y = 24 + i * BANDS_ROW;
        lv_obj_t *name = make_label(p, &lv_font_montserrat_14, COL_TEXT, 8, y + 3);
        lv_label_set_text(name, labels[i]);
        s_band_day[i] = make_label(p, &lv_font_montserrat_20, COL_DIM, 70, y);
        lv_label_set_text(s_band_day[i], "--");
        s_band_night[i] = make_label(p, &lv_font_montserrat_20, COL_DIM, 122, y);
        lv_label_set_text(s_band_night[i], "--");
    }
}

static void set_band(lv_obj_t *l, uint8_t v)
{
    static const char *text[] = {"--", "Poor", "Fair", "Good"};
    static const uint32_t colour[] = {COL_DIM, COL_BAD, COL_WARN, COL_GOOD};
    if (v > BAND_GOOD) {
        v = BAND_UNKNOWN;
    }
    lv_label_set_text(l, text[v]);
    lv_obj_set_style_text_color(l, lv_color_hex(colour[v]), 0);
}

// Highlight whichever column applies at the home station right now.
static void update_band_columns(time_t now, bool valid)
{
    int daytime = -1;
    if (valid && s_de_valid) {
        sun_pos_t sp;
        sun_position(now, &sp);
        double rad = M_PI / 180.0;
        double s = sin(s_de_lat * rad) * sin(sp.declination_deg * rad) +
                   cos(s_de_lat * rad) * cos(sp.declination_deg * rad) * cos((s_de_lon - sp.subsolar_lon_deg) * rad);
        daytime = s > 0;
    }
    if (daytime == s_band_daytime) {
        return;
    }
    s_band_daytime = daytime;
    lv_obj_set_style_text_color(s_band_day_hdr, lv_color_hex(daytime == 1 ? COL_TEXT : COL_DIM), 0);
    lv_obj_set_style_text_color(s_band_night_hdr, lv_color_hex(daytime == 0 ? COL_TEXT : COL_DIM), 0);
    for (int i = 0; i < SOLAR_BANDS; i++) {
        lv_obj_set_style_opa(s_band_day[i], daytime == 0 ? LV_OPA_50 : LV_OPA_COVER, 0);
        lv_obj_set_style_opa(s_band_night[i], daytime == 1 ? LV_OPA_50 : LV_OPA_COVER, 0);
    }
}

static void set_sw(int i, uint32_t colour, const char *fmt, ...)
{
    char buf[16];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    lv_label_set_text(s_sw_val[i], buf);
    lv_obj_set_style_text_color(s_sw_val[i], lv_color_hex(colour), 0);
}

// N0NBH if it's fresh; otherwise estimate on the board from live NOAA flux/Kp, or failing
// that from the last values saved in flash.
static void update_bands(const solar_t *d, time_t now)
{
    uint8_t day[SOLAR_BANDS] = {0}, night[SOLAR_BANDS] = {0};
    int mode = 0, sfi = 0;
    char src[32] = "Bands";

    if (d->have_bands && now - d->bands_at < BANDS_FRESH_S) {
        mode = 1;
        memcpy(day, d->band_day, sizeof(day));
        memcpy(night, d->band_night, sizeof(night));
        strcpy(src, "N0NBH");
    } else if (d->have_sfi && d->have_kp && now - d->sfi_at < BANDS_FRESH_S * 8 &&
               now - d->kp_at < BANDS_FRESH_S) {
        mode = 2;
        sfi = d->sfi;
        solar_estimate_bands(d->sfi, d->kp, day, night);
    } else if (d->have_cached) {
        mode = 3;
        sfi = d->cached_sfi;
        solar_estimate_bands(d->cached_sfi, d->cached_kp, day, night);
    }
    if (mode >= 2) {
        snprintf(src, sizeof(src), "Est. %d", sfi);
    }

    // Redraw only when the source or the data changed.
    static uint8_t last_day[SOLAR_BANDS], last_night[SOLAR_BANDS];
    if (mode == s_band_mode && !memcmp(day, last_day, sizeof(day)) && !memcmp(night, last_night, sizeof(night))) {
        return;
    }
    s_band_mode = mode;
    memcpy(last_day, day, sizeof(day));
    memcpy(last_night, night, sizeof(night));

    lv_label_set_text(s_band_src, src);
    lv_obj_set_style_text_color(s_band_src, lv_color_hex(mode >= 2 ? COL_WARN : COL_DIM), 0);
    for (int i = 0; i < SOLAR_BANDS; i++) {
        set_band(s_band_day[i], day[i]);
        set_band(s_band_night[i], night[i]);
    }
}

static void update_strip(time_t now)
{
    solar_t d;
    solar_get(&d);
    if (d.updated) {
        // Flag the data as stale if nothing has arrived for half an hour.
        long age_min = (long)(now - d.updated) / 60;
        struct tm u;
        gmtime_r(&d.updated, &u);
        char buf[32];
        snprintf(buf, sizeof(buf), age_min >= 30 ? "NOAA %02d:%02dZ (stale)" : "NOAA %02d:%02dZ",
                 u.tm_hour, u.tm_min);
        lv_label_set_text(s_sw_age, buf);
        lv_obj_set_style_text_color(s_sw_age, lv_color_hex(age_min >= 30 ? COL_WARN : COL_DIM), 0);
    }
    update_bands(&d, now);
    if (d.generation == s_sw_gen) {
        return;
    }
    s_sw_gen = d.generation;

    if (d.have_sfi) {
        set_sw(SW_SFI, d.sfi >= 150 ? COL_UTC : d.sfi >= 90 ? COL_GOOD : COL_WARN, "%d", d.sfi);
    }
    if (d.have_kp) {
        set_sw(SW_KP, d.kp >= 5 ? COL_BAD : d.kp >= 4 ? COL_WARN : COL_GOOD, "%.1f", d.kp);
        set_sw(SW_A, d.a >= 30 ? COL_BAD : d.a >= 10 ? COL_WARN : COL_GOOD, "%d", d.a);
    }
    if (d.have_xray) {
        char xr[8];
        solar_xray_class(d.xray, xr, sizeof(xr));
        set_sw(SW_XRAY, xr[0] == 'X' ? COL_BAD : xr[0] == 'M' ? COL_WARN : COL_GOOD, "%s", xr);
    }
    if (d.have_wind) {
        set_sw(SW_WIND, d.wind_kms >= 700 ? COL_BAD : d.wind_kms >= 500 ? COL_WARN : COL_TEXT,
               "%d", d.wind_kms);
    }
    if (d.have_mag) {
        set_sw(SW_BT, d.bt >= 20 ? COL_BAD : d.bt >= 10 ? COL_WARN : COL_TEXT, "%d", d.bt);
        // A strongly southward (negative) Bz is what drives geomagnetic storms.
        set_sw(SW_BZ, d.bz <= -10 ? COL_BAD : d.bz < 0 ? COL_WARN : COL_GOOD, "%+d", d.bz);
    }
}

// Tapping the PSK panel opens its settings: watch our callsign or our grid, and how long spots last.
static lv_obj_t *s_psk_dlg;
static const int s_psk_ages_min[] = {2, 5, 10, 15, 30};
static const char *s_psk_age_map[] = {"2 min", "5 min", "10 min", "15 min", "30 min", ""};

static void close_psk_dialog(lv_event_t *e)
{
    if (s_psk_dlg) {
        lv_obj_delete_async(s_psk_dlg);
        s_psk_dlg = NULL;
    }
}

static void on_psk_mode_pick(lv_event_t *e)
{
    lv_obj_t *m = lv_event_get_target(e);
    psk_set_mode(lv_buttonmatrix_get_selected_button(m) == 1 ? PSK_MODE_GRID : PSK_MODE_CALL);
    s_psk_panel_gen = UINT32_MAX;   // redraw the panel now
    s_last_map = 0;                 // and repaint the map on the next tick
}

static void on_psk_age_pick(lv_event_t *e)
{
    lv_obj_t *m = lv_event_get_target(e);
    uint32_t i = lv_buttonmatrix_get_selected_button(m);
    if (i < sizeof(s_psk_ages_min) / sizeof(s_psk_ages_min[0])) {
        psk_set_age_s(s_psk_ages_min[i] * 60);
        s_psk_panel_gen = UINT32_MAX;
        s_last_map = 0;
    }
}

// One-of-N row of buttons.
static lv_obj_t *make_choice(lv_obj_t *parent, const char **map, int selected, int y, lv_event_cb_t cb)
{
    lv_obj_t *m = lv_buttonmatrix_create(parent);
    lv_buttonmatrix_set_map(m, map);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_buttonmatrix_set_button_ctrl(m, selected, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(m, 440, 56);
    lv_obj_set_pos(m, 16, y);
    lv_obj_set_style_text_font(m, &lv_font_montserrat_20, 0);
    lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return m;
}

static void on_psk_tap(lv_event_t *e)
{
    if (s_psk_dlg) return;
    static char call_btn[24], grid_btn[24];
    static const char *mode_map[] = {call_btn, grid_btn, ""};
    snprintf(call_btn, sizeof(call_btn), "My call  %s", station_call());
    snprintf(grid_btn, sizeof(grid_btn), "My grid  %.4s", station_grid());

    s_psk_dlg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_psk_dlg);
    lv_obj_set_size(s_psk_dlg, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(s_psk_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_psk_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(s_psk_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_psk_dlg, close_psk_dialog, LV_EVENT_CLICKED, NULL);   // tap outside to close

    lv_obj_t *p = lv_obj_create(s_psk_dlg);
    lv_obj_set_size(p, 472, 290);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x16213A), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(0x33445E), 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);   // taps inside the panel don't close it

    lv_label_set_text(make_label(p, &lv_font_montserrat_20, COL_TEXT, 16, 12), "PSKReporter");
    lv_label_set_text(make_label(p, &lv_font_montserrat_14, COL_DIM, 16, 44), "Watch");
    make_choice(p, mode_map, psk_mode() == PSK_MODE_GRID, 64, on_psk_mode_pick);
    lv_label_set_text(make_label(p, &lv_font_montserrat_14, COL_DIM, 16, 130), "Remove spots after");
    int sel = 1;
    for (int i = 0; i < 5; i++) {
        if (s_psk_ages_min[i] * 60 == psk_window_s()) sel = i;
    }
    make_choice(p, s_psk_age_map, sel, 150, on_psk_age_pick);

    lv_obj_t *done = lv_button_create(p);
    lv_obj_set_size(done, 120, 44);
    lv_obj_align(done, LV_ALIGN_BOTTOM_RIGHT, -16, -14);
    lv_obj_t *t = lv_label_create(done);
    lv_label_set_text(t, "Done");
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_center(t);
    lv_obj_add_event_cb(done, close_psk_dialog, LV_EVENT_CLICKED, NULL);
}

static void build_psk(lv_obj_t *scr)
{
    lv_obj_t *p = s_psk_panel = lv_obj_create(scr);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, PSK_W, PSK_H);
    lv_obj_set_pos(p, UI_SX(470), DISPLAY_H - STRIP_H - PSK_H - 6);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_60, 0);
    lv_obj_set_style_radius(p, 6, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p, on_psk_tap, LV_EVENT_CLICKED, NULL);
    // Brief highlight while pressed, so a tap visibly registers.
    lv_obj_set_style_bg_color(p, lv_color_hex(0x203048), LV_STATE_PRESSED);

    s_psk_hdr = make_label(p, &lv_font_montserrat_14, COL_UTC, 8, 5);
    lv_label_set_text(s_psk_hdr, "");
    lv_label_set_text(make_label(p, &lv_font_montserrat_14, COL_DIM, 98, 5), "TX");
    lv_label_set_text(make_label(p, &lv_font_montserrat_14, COL_DIM, 140, 5), "RX");

    for (int i = 0; i < PSK_ROWS; i++) {
        int y = 24 + i * BANDS_ROW;
        s_psk_swatch[i] = lv_obj_create(p);
        lv_obj_remove_style_all(s_psk_swatch[i]);
        lv_obj_set_size(s_psk_swatch[i], 8, 8);
        lv_obj_set_pos(s_psk_swatch[i], 8, y + 8);
        lv_obj_set_style_radius(s_psk_swatch[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s_psk_swatch[i], LV_OPA_COVER, 0);
        lv_obj_add_flag(s_psk_swatch[i], LV_OBJ_FLAG_HIDDEN);
        s_psk_band[i] = make_label(p, &lv_font_montserrat_14, COL_TEXT, 22, y + 3);
        s_psk_tx[i] = make_label(p, &lv_font_montserrat_20, COL_TEXT, 98, y);
        s_psk_rx[i] = make_label(p, &lv_font_montserrat_20, COL_TEXT, 140, y);
    }
    s_psk_dx = make_label(p, &lv_font_montserrat_14, COL_DIM, 8, 24 + PSK_ROWS * BANDS_ROW + 4);
    lv_label_set_long_mode(s_psk_dx, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(s_psk_dx, PSK_W - 12);
    lv_label_set_text(s_psk_dx, "no spots yet");
}

// TX = stations that decoded us, RX = stations we decoded. Shows the four busiest bands and
// the farthest station that heard us.
static void update_psk_panel(uint32_t gen)
{
    int connected = psk_connected();
    if (gen == s_psk_panel_gen && connected == s_psk_was_connected) {
        return;
    }
    s_psk_panel_gen = gen;
    s_psk_was_connected = connected;
    bool grid = psk_mode() == PSK_MODE_GRID;
    if (connected) {
        lv_label_set_text_fmt(s_psk_hdr, "%s %dm", psk_mode_label(), psk_window_s() / 60);
    } else {
        lv_label_set_text(s_psk_hdr, "PSK offline");
    }
    lv_obj_set_style_text_color(s_psk_hdr, lv_color_hex(connected ? COL_UTC : COL_WARN), 0);

    int n = psk_get_spots(s_psk_spots, PSK_MAX_SPOTS);
    int tx[PSK_BAND_COUNT] = {0}, rx[PSK_BAND_COUNT] = {0};
    const psk_spot_t *far = NULL;
    for (int i = 0; i < n; i++) {
        const psk_spot_t *sp = &s_psk_spots[i];
        if (sp->heard_me) {
            tx[sp->band]++;
            if (!far || sp->km > far->km) far = sp;
        } else {
            rx[sp->band]++;
        }
    }

    bool used[PSK_BAND_COUNT] = {0};
    for (int row = 0; row < PSK_ROWS; row++) {
        int best = -1;
        for (int b = 0; b < PSK_BAND_COUNT; b++) {
            if (!used[b] && tx[b] + rx[b] > 0 && (best < 0 || tx[b] + rx[b] > tx[best] + rx[best])) {
                best = b;
            }
        }
        if (best < 0) {
            lv_obj_add_flag(s_psk_swatch[row], LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(s_psk_band[row], "");
            lv_label_set_text(s_psk_tx[row], "");
            lv_label_set_text(s_psk_rx[row], "");
            continue;
        }
        used[best] = true;
        lv_obj_remove_flag(s_psk_swatch[row], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_psk_swatch[row], lv_color_hex(psk_band_colours[best]), 0);
        lv_label_set_text(s_psk_band[row], psk_band_names[best]);
        lv_label_set_text_fmt(s_psk_tx[row], "%d", tx[best]);
        lv_label_set_text_fmt(s_psk_rx[row], "%d", rx[best]);
    }

    if (far) {
        lv_label_set_text_fmt(s_psk_dx, "DX %s %d %s", far->call, settings_dist(far->km), settings_dist_unit());
        lv_obj_set_style_text_color(s_psk_dx, lv_color_hex(COL_TEXT), 0);
    } else {
        lv_label_set_text(s_psk_dx, !n ? "no spots yet" : grid ? "no TX from here yet" : "nobody has heard you yet");
        lv_obj_set_style_text_color(s_psk_dx, lv_color_hex(COL_DIM), 0);
    }
}

// Pushes the current callsign/grid into every place that shows or depends on them.
static void apply_station(void)
{
    s_station_gen = station_generation();
    s_de_valid = station_latlon(&s_de_lat, &s_de_lon);
    lv_label_set_text(s_call, station_call());
    lv_label_set_text_fmt(s_grid_info, "%s  " LV_SYMBOL_EDIT, station_grid());
    if (s_de_valid) {
        lv_obj_remove_flag(s_de, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_de_label, LV_OBJ_FLAG_HIDDEN);
        place_on_map(s_de, s_de_lat, s_de_lon);
        lv_label_set_text(s_de_label, station_call());
        int x, y;
        greyline_project(s_de_lat, s_de_lon, &x, &y);
        lv_obj_set_pos(s_de_label, x > MAP_W - 90 ? x - 80 : x + 9, MAP_Y + y - 8);
    } else {
        lv_obj_add_flag(s_de, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_de_label, LV_OBJ_FLAG_HIDDEN);
    }
    s_band_daytime = -1;   // re-evaluate day/night at the new location
    if (s_dxp_panel) {
        dxp_update(time(NULL));   // bearings are from the new location
        s_last_map = 0;
    }
    sat_recompute();       // passes depend on where we are
}

// In GPS mode the station grid follows the receiver (6-character square, so a few km of movement).
static void follow_gps_location(void)
{
    if (timesrc_get() != TIMESRC_GPS) return;
    gps_status_t g;
    gps_status(&g);
    if (!g.fix) return;
    char grid[7];
    latlon_to_maidenhead(g.lat, g.lon, grid);
    if (strcasecmp(grid, station_grid()) != 0 && station_set(station_call(), grid)) {
        ESP_LOGI(TAG, "grid from GPS: %s", grid);
        apply_station();
        psk_station_changed();
        s_last_map = 0;
    }
}

static void close_editor(void)
{
    if (s_edit_layer) {
        lv_obj_delete(s_edit_layer);
        s_edit_layer = s_ta_call = s_ta_grid = s_edit_err = s_kb = NULL;
    }
}

static void editor_save(void)
{
    const char *call = lv_textarea_get_text(s_ta_call), *grid = lv_textarea_get_text(s_ta_grid);
    if (!station_call_valid(call)) {
        lv_label_set_text(s_edit_err, "Callsign: 3-12 letters/digits, e.g. KC9MNE");
        return;
    }
    if (!station_grid_valid(grid)) {
        lv_label_set_text(s_edit_err, "Grid: 4 or 6 characters, e.g. EN52 or EN52WA");
        return;
    }
    bool changed = strcasecmp(call, station_call()) != 0 || strcasecmp(grid, station_grid()) != 0;
    if (changed && station_set(call, grid)) {
        apply_station();
        psk_station_changed();
        s_last_map = 0;   // repaint now (PSK spots were cleared)
    }
    close_editor();
}

static void on_kb_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) editor_save();
    else if (code == LV_EVENT_CANCEL) close_editor();
}

static void on_ta_focus(lv_event_t *e)
{
    lv_keyboard_set_textarea(s_kb, lv_event_get_target(e));
}

static lv_obj_t *make_field(lv_obj_t *parent, const char *caption, const char *value, int max_len, int y)
{
    lv_obj_t *l = make_label(parent, &lv_font_montserrat_20, COL_DIM, 16, y + 10);
    lv_label_set_text(l, caption);
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, max_len);
    lv_textarea_set_accepted_chars(ta, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/");
    lv_textarea_set_text(ta, value);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_20, 0);
    lv_obj_set_size(ta, 220, 44);
    lv_obj_set_pos(ta, 80, y);
    lv_obj_add_event_cb(ta, on_ta_focus, LV_EVENT_FOCUSED, NULL);
    return ta;
}

// Keyboard laid out for callsigns: digits always visible, no space bar.
static const char *const s_kb_map[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "Z", "X", "C", "V", "B", "N", "M", "/", "\n",
    LV_SYMBOL_CLOSE, LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, LV_SYMBOL_OK, "",
};
static const lv_buttonmatrix_ctrl_t s_kb_ctrl[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 2,
};

static void open_editor(lv_event_t *e)
{
    if (s_edit_layer) return;
    s_edit_layer = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_edit_layer);
    lv_obj_set_size(s_edit_layer, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(s_edit_layer, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_edit_layer, LV_OPA_70, 0);
    lv_obj_add_flag(s_edit_layer, LV_OBJ_FLAG_CLICKABLE);   // swallow taps meant for the clock behind

    lv_obj_t *p = lv_obj_create(s_edit_layer);
    lv_obj_set_size(p, 560, 190);
    lv_obj_align(p, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x16213A), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(0x33445E), 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(p, 0, 0);

    lv_label_set_text(make_label(p, &lv_font_montserrat_20, COL_TEXT, 16, 10), "Station");
    lv_label_set_text(make_label(p, &lv_font_montserrat_14, COL_DIM, 330, 62),
                      "Saved to the board.\nPSK spots restart\nfor the new station.");
    s_ta_call = make_field(p, "Call", station_call(), 12, 44);
    s_ta_grid = make_field(p, "Grid", station_grid(), 6, 98);
    s_edit_err = make_label(p, &lv_font_montserrat_14, COL_BAD, 16, 154);

    s_kb = lv_keyboard_create(s_edit_layer);
    lv_obj_set_size(s_kb, DISPLAY_W, 270);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_map(s_kb, LV_KEYBOARD_MODE_USER_1, (const char **)s_kb_map, s_kb_ctrl);
    lv_keyboard_set_mode(s_kb, LV_KEYBOARD_MODE_USER_1);
    lv_obj_set_style_text_font(s_kb, &lv_font_montserrat_20, 0);
    lv_obj_add_event_cb(s_kb, on_kb_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_kb, on_kb_event, LV_EVENT_CANCEL, NULL);
    lv_keyboard_set_textarea(s_kb, s_ta_call);
    lv_obj_add_state(s_ta_call, LV_STATE_FOCUSED);
}

static void update_iss_marker(time_t now)
{
    int used = 0;
    if (s_iss_on) {
        int n = sat_count();
        for (int i = 0; i < n && used < SAT_MAX_SEL; i++) {
            sat_info_t info;
            double lat, lon, alt;
            if (!sat_info(i, &info) || !info.selected || !sat_position(i, now, &lat, &lon, &alt)) continue;
            lv_obj_t *dot = s_sat_dot[used], *lbl = s_sat_lbl[used];
            // The featured satellite is a bigger white dot; the others small and cyan.
            int size = info.featured ? 14 : 10;
            lv_obj_set_size(dot, size, size);
            lv_obj_set_style_bg_color(dot, lv_color_hex(info.featured ? 0xFFFFFF : 0x5CD0FF), 0);
            place_on_map(dot, lat, lon);
            lv_label_set_text(lbl, info.name);
            int x, y;
            greyline_project(lat, lon, &x, &y);
            lv_obj_set_pos(lbl, x > MAP_W - 70 ? x - 64 : x + 9, MAP_Y + y - 20);
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(lbl, LV_OBJ_FLAG_HIDDEN);
            used++;
        }
    }
    for (int i = used; i < SAT_MAX_SEL; i++) {
        lv_obj_add_flag(s_sat_dot[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_sat_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }
}

typedef struct { bool *flag; const char *key; } layer_t;

static void save_layer(const char *key, bool on)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, key, on);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void on_layer_btn(lv_event_t *e)
{
    layer_t *l = lv_event_get_user_data(e);
    *l->flag = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    save_layer(l->key, *l->flag);
    s_last_map = 0;                 // repaint on the next tick
    update_iss_marker(time(NULL));
}

static void make_layer_button(lv_obj_t *scr, const char *text, int x, layer_t *l)
{
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, l->key, &v) == ESP_OK) *l->flag = v;
        nvs_close(h);
    }
    lv_obj_t *b = lv_button_create(scr);
    lv_obj_set_size(b, 56, 30);
    lv_obj_set_pos(b, x, MAP_Y + 6);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x223047), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2E7DBA), LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(b, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    if (*l->flag) lv_obj_add_state(b, LV_STATE_CHECKED);
    lv_obj_t *t = lv_label_create(b);
    lv_label_set_text(t, text);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0);
    lv_obj_center(t);
    lv_obj_add_event_cb(b, on_layer_btn, LV_EVENT_VALUE_CHANGED, l);
}

static void apply_psk_view(void)
{
    static const uint32_t colour[PSK_VIEW_COUNT] = {0x2E7DBA, 0x5B4BB0, 0x1F7A72, 0x223047};
    static const char *text[PSK_VIEW_COUNT] = {"PSK", "\xE2\x80\xA2 PSK", LV_SYMBOL_LIST " PSK", "PSK"};
    s_psk_on = s_psk_view == PSK_VIEW_ALL || s_psk_view == PSK_VIEW_MAP;
    bool box = s_psk_view == PSK_VIEW_ALL || s_psk_view == PSK_VIEW_BOX;
    if (!box) lv_obj_add_flag(s_psk_panel, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_psk_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(s_psk_btn, lv_color_hex(colour[s_psk_view]), 0);
    lv_label_set_text(s_psk_btn_label, text[s_psk_view]);
    lv_obj_set_style_text_color(s_psk_btn_label, lv_color_hex(s_psk_view == PSK_VIEW_OFF ? COL_DIM : COL_TEXT), 0);
}

static void on_psk_btn(lv_event_t *e)
{
    s_psk_view = (s_psk_view + 1) % PSK_VIEW_COUNT;
    save_layer("pskv", (uint8_t)s_psk_view);
    apply_psk_view();
    s_last_map = 0;
}

static void make_psk_button(lv_obj_t *scr, int x)
{
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "pskv", &v) == ESP_OK && v < PSK_VIEW_COUNT) s_psk_view = v;
        nvs_close(h);
    }
    s_psk_btn = lv_button_create(scr);
    lv_obj_set_size(s_psk_btn, 56, 30);
    lv_obj_set_pos(s_psk_btn, x, MAP_Y + 6);
    lv_obj_set_style_bg_opa(s_psk_btn, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(s_psk_btn, 0, 0);
    s_psk_btn_label = lv_label_create(s_psk_btn);
    lv_obj_set_style_text_font(s_psk_btn_label, &lv_font_montserrat_14, 0);
    lv_obj_center(s_psk_btn_label);
    lv_obj_add_event_cb(s_psk_btn, on_psk_btn, LV_EVENT_CLICKED, NULL);
    apply_psk_view();
}

static void build_layers(lv_obj_t *scr)
{
    static layer_t dx = {&s_dx_on, "dx"}, pota = {&s_pota_on, "pota"}, iss = {&s_iss_on, "iss"};

    for (int i = 0; i < POTA_LABELS; i++) {
        s_pota_lbl[i] = make_label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0);
        lv_obj_set_style_bg_color(s_pota_lbl[i], lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_pota_lbl[i], LV_OPA_60, 0);
        lv_obj_set_style_pad_hor(s_pota_lbl[i], 2, 0);
        lv_obj_add_flag(s_pota_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }

    for (int i = 0; i < DX_LABELS; i++) {
        s_dx_lbl[i] = make_label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0);
        lv_obj_set_style_bg_color(s_dx_lbl[i], lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_dx_lbl[i], LV_OPA_60, 0);
        lv_obj_set_style_pad_hor(s_dx_lbl[i], 2, 0);
        lv_obj_add_flag(s_dx_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }

    for (int i = 0; i < SAT_MAX_SEL; i++) {
        s_sat_dot[i] = make_dot(scr, 10, 0x5CD0FF, 0x1A1A1A);
        s_sat_lbl[i] = make_label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0);
        lv_obj_set_style_bg_color(s_sat_lbl[i], lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_sat_lbl[i], LV_OPA_50, 0);
        lv_obj_set_style_pad_hor(s_sat_lbl[i], 3, 0);
        lv_obj_add_flag(s_sat_dot[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_sat_lbl[i], LV_OBJ_FLAG_HIDDEN);
    }

    // Top-right corner of the map, over the Arctic Ocean.
    make_psk_button(scr, DISPLAY_W - 248);
    make_layer_button(scr, "DX", DISPLAY_W - 186, &dx);
    make_layer_button(scr, "POTA", DISPLAY_W - 124, &pota);
    make_layer_button(scr, "SAT", DISPLAY_W - 62, &iss);
}

// ---------------- Wi-Fi dialog ----------------
// Opening it only scans; nothing changes until a different network is picked AND confirmed.
static lv_obj_t *s_wifi_dlg, *s_wifi_panel, *s_wifi_status, *s_wifi_list, *s_wifi_confirm, *s_wifi_pw, *s_wifi_kb;
static lv_timer_t *s_wifi_timer;
static char s_wifi_pick[33];
static bool s_wifi_pick_open;

static void close_wifi_dialog(lv_event_t *e)
{
    if (s_wifi_timer) {
        lv_timer_delete(s_wifi_timer);
        s_wifi_timer = NULL;
    }
    if (s_wifi_dlg) {
        lv_obj_delete_async(s_wifi_dlg);
        s_wifi_dlg = s_wifi_panel = s_wifi_list = s_wifi_status = s_wifi_confirm = s_wifi_pw = s_wifi_kb = NULL;
    }
}

static void wifi_status_text(void)
{
    if (!s_wifi_status || s_wifi_confirm) return;
    switch (net_state()) {
    case NET_CONNECTED: {
        char failed[33];
        int code;
        const char *why = net_switch_failure(failed, sizeof(failed), &code);
        if (why) {
            char c[24] = "";
            if (code > 0) snprintf(c, sizeof(c), " (code %d)", code);
            lv_label_set_text_fmt(s_wifi_status, "Couldn't join %s: %s%s.\nBack on %s   %s   %d dBm", failed, why, c,
                                  net_ssid(), net_ip(), net_rssi());
        } else {
            lv_label_set_text_fmt(s_wifi_status, "Connected to %s\n%s   %d dBm", net_ssid(), net_ip(), net_rssi());
        }
        break;
    }
    case NET_CONNECTING: {
        int code;
        const char *why = net_last_error(&code);
        char c[24] = "";
        if (code > 0) snprintf(c, sizeof(c), " (code %d)", code);
        if (why[0]) lv_label_set_text_fmt(s_wifi_status, "Connecting to %s%s...\nLast try: %s%s", net_ssid(),
                                          net_wifi6_off() ? " without Wi-Fi 6" : "", why, c);
        else lv_label_set_text_fmt(s_wifi_status, "Connecting to %s...", net_ssid());
        break;
    }
    default:
        lv_label_set_text(s_wifi_status, "No network chosen yet");
    }
}

static lv_obj_t *dialog_button(lv_obj_t *parent, const char *text, int x, int y, int w, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 40);
    lv_obj_set_pos(b, x, y);
    lv_obj_t *t = lv_label_create(b);
    lv_label_set_text(t, text);
    lv_obj_center(t);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

// Back from the confirm page to the network list, changing nothing.
static void wifi_back_to_list(lv_event_t *e)
{
    if (s_wifi_kb) {
        lv_obj_delete(s_wifi_kb);
        s_wifi_kb = NULL;
    }
    if (s_wifi_confirm) {
        lv_obj_delete(s_wifi_confirm);
        s_wifi_confirm = s_wifi_pw = NULL;
    }
    lv_obj_set_height(s_wifi_panel, 420);
    lv_obj_center(s_wifi_panel);
    lv_obj_remove_flag(s_wifi_list, LV_OBJ_FLAG_HIDDEN);
    wifi_status_text();
}

static void wifi_confirm_connect(lv_event_t *e)
{
    net_connect(s_wifi_pick, s_wifi_pw ? lv_textarea_get_text(s_wifi_pw) : "");
    close_wifi_dialog(NULL);
}

static void on_wifi_kb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_READY) wifi_confirm_connect(e);
    else wifi_back_to_list(e);
}

// Confirm page: "Connect to X?", plus a password box and keyboard for secured networks.
static void show_wifi_confirm(void)
{
    lv_obj_add_flag(s_wifi_list, LV_OBJ_FLAG_HIDDEN);
    int h = s_wifi_pick_open ? 170 : 200;
    lv_obj_set_height(s_wifi_panel, h);
    if (s_wifi_pick_open) lv_obj_center(s_wifi_panel);
    else lv_obj_align(s_wifi_panel, LV_ALIGN_TOP_MID, 0, 0);   // leave room for the keyboard
    lv_label_set_text_fmt(s_wifi_status, s_wifi_pick_open ? "Connect to %s?\nIt's an open network (no password)."
                                                          : "Connect to %s?\nEnter its password:", s_wifi_pick);

    s_wifi_confirm = lv_obj_create(s_wifi_panel);
    lv_obj_remove_style_all(s_wifi_confirm);
    lv_obj_set_size(s_wifi_confirm, 520, h - 80);
    lv_obj_set_pos(s_wifi_confirm, 0, 80);
    lv_obj_remove_flag(s_wifi_confirm, LV_OBJ_FLAG_SCROLLABLE);
    int by = 16;
    if (!s_wifi_pick_open) {
        s_wifi_pw = lv_textarea_create(s_wifi_confirm);
        lv_textarea_set_one_line(s_wifi_pw, true);
        lv_textarea_set_max_length(s_wifi_pw, 64);
        lv_obj_set_style_text_font(s_wifi_pw, &lv_font_montserrat_20, 0);
        lv_obj_set_size(s_wifi_pw, 280, 46);
        lv_obj_set_pos(s_wifi_pw, 16, 8);
        lv_obj_add_state(s_wifi_pw, LV_STATE_FOCUSED);
        by = 12;

        s_wifi_kb = lv_keyboard_create(s_wifi_dlg);
        lv_obj_set_size(s_wifi_kb, DISPLAY_W, 270);
        lv_obj_align(s_wifi_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_text_font(s_wifi_kb, &lv_font_montserrat_20, 0);
        lv_keyboard_set_textarea(s_wifi_kb, s_wifi_pw);
        lv_obj_add_event_cb(s_wifi_kb, on_wifi_kb, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(s_wifi_kb, on_wifi_kb, LV_EVENT_CANCEL, NULL);
    }
    dialog_button(s_wifi_confirm, LV_SYMBOL_OK " Connect", s_wifi_pick_open ? 270 : 304, by, 110, wifi_confirm_connect);
    dialog_button(s_wifi_confirm, "Cancel", s_wifi_pick_open ? 390 : 420, by, s_wifi_pick_open ? 110 : 84, wifi_back_to_list);
}

static void on_wifi_pick(lv_event_t *e)
{
    net_ap_t *ap = lv_event_get_user_data(e);
    // The connected network can be picked too, to type its password again (e.g. after it was
    // changed); if that fails the clock goes back to the saved one.
    strlcpy(s_wifi_pick, ap->ssid, sizeof(s_wifi_pick));
    s_wifi_pick_open = ap->open;
    show_wifi_confirm();
}

static void fill_wifi_list(void)
{
    static net_ap_t aps[20];
    int n = net_scan_results(aps, 20);
    lv_obj_clean(s_wifi_list);
    if (!n) {
        lv_list_add_text(s_wifi_list, "No networks found");
        return;
    }
    for (int i = 0; i < n; i++) {
        bool current = !strcmp(aps[i].ssid, net_ssid()) && net_state() == NET_CONNECTED;
        char text[96];
        snprintf(text, sizeof(text), "%s   %d dBm%s%s", aps[i].ssid, aps[i].rssi, aps[i].open ? "   (open)" : "",
                 current ? "   (connected)" : "");
        lv_obj_t *b = lv_list_add_button(s_wifi_list, current ? LV_SYMBOL_OK : aps[i].open ? LV_SYMBOL_WIFI : LV_SYMBOL_EYE_CLOSE, text);
        lv_obj_set_style_text_font(b, &lv_font_montserrat_20, 0);
        if (current) {
            lv_obj_set_style_text_color(b, lv_color_hex(COL_GOOD), 0);
        }
        lv_obj_add_event_cb(b, on_wifi_pick, LV_EVENT_CLICKED, &aps[i]);
    }
}

static void wifi_poll(lv_timer_t *t)
{
    if (!s_wifi_dlg) return;
    wifi_status_text();
    if (s_wifi_list && net_scan_done() && lv_obj_get_user_data(s_wifi_list) == NULL) {
        lv_obj_set_user_data(s_wifi_list, (void *)1);   // filled once per scan
        fill_wifi_list();
    }
}

static void start_wifi_scan(lv_event_t *e)
{
    if (s_wifi_confirm) return;
    lv_obj_clean(s_wifi_list);
    lv_obj_set_user_data(s_wifi_list, NULL);
    lv_list_add_text(s_wifi_list, net_scan_start() ? "Scanning..." : "Scan failed, try again");
}

static void open_wifi_dialog(lv_event_t *e)
{
    if (s_wifi_dlg) return;
    s_wifi_dlg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_wifi_dlg);
    lv_obj_set_size(s_wifi_dlg, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(s_wifi_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_wifi_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(s_wifi_dlg, LV_OBJ_FLAG_CLICKABLE);   // swallows taps; use Close to leave

    s_wifi_panel = lv_obj_create(s_wifi_dlg);
    lv_obj_t *p = s_wifi_panel;
    lv_obj_set_size(p, 520, 420);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x16213A), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(0x33445E), 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);

    lv_label_set_text(make_label(p, &lv_font_montserrat_20, COL_TEXT, 16, 12), LV_SYMBOL_WIFI "  Wi-Fi");
    s_wifi_status = make_label(p, &lv_font_montserrat_14, COL_DIM, 16, 40);
    lv_obj_set_width(s_wifi_status, 488);
    lv_label_set_long_mode(s_wifi_status, LV_LABEL_LONG_WRAP);   // room for a failure reason
    wifi_status_text();

    dialog_button(p, LV_SYMBOL_REFRESH " Scan", 280, 10, 110, start_wifi_scan);
    dialog_button(p, LV_SYMBOL_CLOSE " Close", 400, 10, 104, close_wifi_dialog);

    s_wifi_list = lv_list_create(p);
    lv_obj_set_size(s_wifi_list, 488, 290);
    lv_obj_set_pos(s_wifi_list, 16, 116);
    lv_obj_set_style_bg_color(s_wifi_list, lv_color_hex(0x0F182B), 0);
    // Scanning interrupts a connection attempt, so don't start one by itself mid-attempt.
    if (net_state() != NET_CONNECTING) start_wifi_scan(NULL);
    else lv_list_add_text(s_wifi_list, "Connecting... tap Scan to look for other networks");
    s_wifi_timer = lv_timer_create(wifi_poll, 300, NULL);
}

// Tap the time icon: switch between NTP (cloud) and GPS (satellite).
static void on_time_icon(lv_event_t *e)
{
    timesrc_set(timesrc_get() == TIMESRC_GPS ? TIMESRC_NTP : TIMESRC_GPS);
    update_header(time(NULL), time(NULL) > CLOCK_VALID_AFTER);
}

static lv_obj_t *make_tap_target(lv_obj_t *scr, int x, int y, int w, int h, lv_event_cb_t cb)
{
    lv_obj_t *o = lv_obj_create(scr);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x203048), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_style_radius(o, 4, 0);
    lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, NULL);
    return o;
}

// Backlight: the Settings brightness, or the night level while the sun is more than 6 degrees
// below the horizon at the station (if dimming is on). Re-checked each minute and on any change.
static uint32_t s_settings_seen = UINT32_MAX;
static int s_backlight = -1;

static void update_backlight(time_t now, bool valid, bool force)
{
    int want = settings_brightness();
    if (settings_dim() && valid && s_de_valid) {
        sun_pos_t sp;
        sun_position(now, &sp);
        const double r = M_PI / 180.0;
        double el = asin(sin(s_de_lat * r) * sin(sp.declination_deg * r) +
                         cos(s_de_lat * r) * cos(sp.declination_deg * r) * cos((s_de_lon - sp.subsolar_lon_deg) * r)) / r;
        if (el < -6.0) want = settings_dim_brightness();
    }
    if (want != s_backlight || force) {
        s_backlight = want;
        display_set_backlight(want);
    }
}

static void tick_cb(lv_timer_t *t)
{
    time_t now = time(NULL);
    if (now == s_last_second) {
        return;
    }
    s_last_second = now;
    bool valid = now > CLOCK_VALID_AFTER;
    if (station_generation() != s_station_gen) {
        apply_station();
    }
    if (now % 10 == 0) {
        follow_gps_location();
    }
    if (sat_generation() != s_sat_seen_gen) {   // new elements, passes or selection: redraw now
        s_sat_seen_gen = sat_generation();
        update_iss_marker(now);
        s_last_map = 0;
    }
    update_header(now, valid);
    update_strip(now);
    update_band_columns(now, valid);
    // The terminator moves ~0.5 px per minute at this scale, so redraw once a minute
    // (and straight away when the clock first becomes valid).
    uint32_t psk_gen = psk_generation();
    int map_every = s_iss_on ? ISS_MAP_EVERY_S : 60;
    if (valid != s_map_had_sun || now - s_last_map >= map_every ||
        ((psk_gen != s_psk_drawn_gen || dx_generation() != s_dx_drawn_gen || pota_generation() != s_pota_drawn_gen) &&
         now - s_last_map >= PSK_MAP_MIN_S)) {
        update_map(now, valid);
    }
    update_psk_panel(psk_gen);
    if (now % 2 == 0) {
        update_iss_marker(now);
    }
    if (now % 60 == 0) dxp_update(now);   // its sunrise/sunset roll over each day
    if (settings_generation() != s_settings_seen) {
        // Units, clock format or brightness changed: redraw what shows them.
        s_settings_seen = settings_generation();
        dxp_update(now);
        s_psk_panel_gen = UINT32_MAX;
        update_backlight(now, valid, true);
    } else if (now % 60 == 0) {
        update_backlight(now, valid, false);
    }
}

__attribute__((unused)) static void end_colour_test(lv_timer_t *t)
{
    lv_obj_delete(s_test_layer);
    s_test_layer = NULL;
}

// Red / green / blue bars for a few seconds at start-up, to confirm the panel colour order.
__attribute__((unused)) static void show_colour_test(void)
{
    static const struct { uint32_t c; const char *name; } bars[] = {
        {0xFF0000, "RED"}, {0x00FF00, "GREEN"}, {0x0000FF, "BLUE"},
    };
    s_test_layer = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_test_layer);
    lv_obj_set_size(s_test_layer, DISPLAY_W, DISPLAY_H);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *bar = lv_obj_create(s_test_layer);
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, DISPLAY_W / 3 + (i == 2 ? DISPLAY_W % 3 : 0), DISPLAY_H);
        lv_obj_set_pos(bar, i * (DISPLAY_W / 3), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(bars[i].c), 0);
        lv_obj_t *l = lv_label_create(bar);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_40, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
        lv_label_set_text(l, bars[i].name);
        lv_obj_center(l);
    }
    lv_timer_t *t = lv_timer_create(end_colour_test, 4000, NULL);
    lv_timer_set_repeat_count(t, 1);
}

const lv_image_dsc_t *ui_map_image(void) { return &s_map_dsc; }

void ui_label_printf(lv_obj_t *label, const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    lv_label_set_text(label, buf);
}

esp_err_t ui_start(void)
{
    s_map_px = heap_caps_malloc(MAP_W * MAP_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!s_map_px) {
        return ESP_ERR_NO_MEM;
    }
    s_psk_spots = heap_caps_malloc(PSK_MAX_SPOTS * sizeof(psk_spot_t), MALLOC_CAP_SPIRAM);
    s_dx_spots = heap_caps_malloc(DX_MAX_SPOTS * sizeof(dx_spot_t), MALLOC_CAP_SPIRAM);
    s_pota_spots = heap_caps_malloc(POTA_MAX_SPOTS * sizeof(pota_spot_t), MALLOC_CAP_SPIRAM);
    if (!s_psk_spots || !s_dx_spots || !s_pota_spots) {
        return ESP_ERR_NO_MEM;
    }

    s_map_dsc = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565,
            .w = MAP_W,
            .h = MAP_H,
            .stride = MAP_W * sizeof(uint16_t),
        },
        .data_size = MAP_W * MAP_H * sizeof(uint16_t),
        .data = (const uint8_t *)s_map_px,
    };

    if (!lvgl_port_lock(0)) {
        return ESP_FAIL;
    }
    lv_obj_t *scr = lv_screen_active();
    // On the bigger panels the 800x480 UI sits centred; dialogs on the top layer follow it.
    display_frame(scr);
    display_frame(lv_layer_top());
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Header: two clocks on the left, an info column, then the station (tap to edit).
    s_utc_title = make_label(scr, &lv_font_montserrat_14, COL_UTC, UI_SX(12), HY(6));
    s_utc_time = make_label(scr, &FONT_CLOCK, COL_TEXT, UI_SX(10), HY(26));
    s_loc_title = make_label(scr, &lv_font_montserrat_14, COL_LOCAL, UI_SX(228), HY(6));
    s_loc_time = make_label(scr, &FONT_CLOCK, COL_TEXT, UI_SX(226), HY(26));
    // Sun line: a yellow sun icon, then rise and set times.
    lv_obj_t *sun_icon = lv_image_create(scr);
    lv_image_set_src(sun_icon, &icon_sun);
    lv_obj_set_pos(sun_icon, UI_SX(446), HY(6));
    lv_obj_set_style_image_recolor(sun_icon, lv_color_hex(0xFFD24A), 0);
    lv_obj_set_style_image_recolor_opa(sun_icon, LV_OPA_COVER, 0);
    s_info_sun = make_label(scr, &lv_font_montserrat_14, COL_TEXT, UI_SX(446) + 24, HY(8));
    // Moon line: an icon drawn at the current phase, then illumination and phase name.
    s_moon_icon = lv_image_create(scr);
    lv_image_set_src(s_moon_icon, icon_moon_phases[ICON_MOON_PHASES / 2]);
    lv_obj_set_pos(s_moon_icon, UI_SX(446), HY(29));
    lv_obj_set_style_image_recolor(s_moon_icon, lv_color_hex(0xEDE8D5), 0);
    lv_obj_set_style_image_recolor_opa(s_moon_icon, LV_OPA_COVER, 0);
    s_info_moon = make_label(scr, &lv_font_montserrat_14, COL_TEXT, UI_SX(446) + 24, HY(31));
    s_info_iss = make_label(scr, &lv_font_montserrat_14, COL_TEXT, UI_SX(446), HY(54));
    // The column ends where the station block starts; anything longer scrolls instead of
    // running into the status icons.
    lv_obj_t *info[] = {s_info_sun, s_info_moon, s_info_iss};
    for (int i = 0; i < 3; i++) {
        lv_obj_set_width(info[i], UI_SX(626) - UI_SX(446) - (i < 2 ? 24 : 0) - 2);
        lv_label_set_long_mode(info[i], LV_LABEL_LONG_SCROLL_CIRCULAR);
    }
    s_call = make_label(scr, &lv_font_montserrat_30, COL_TEXT, UI_SX(626) + 6, HY(4));
    s_grid_info = make_label(scr, &lv_font_montserrat_14, COL_DIM, UI_SX(626) + 8, HY(40));
    // Status row: Wi-Fi icon, time-source icon, short text. Each icon has its own tap target.
    make_tap_target(scr, UI_SX(626), HY(56), 30, 24, open_wifi_dialog);
    make_tap_target(scr, UI_SX(626) + 32, HY(56), 30, 24, on_time_icon);
    s_wifi_icon = make_label(scr, &lv_font_montserrat_20, COL_WARN, UI_SX(626) + 6, HY(57));
    lv_label_set_text(s_wifi_icon, LV_SYMBOL_WIFI);
    s_time_icon = lv_image_create(scr);
    lv_image_set_src(s_time_icon, &icon_cloud);
    lv_obj_set_pos(s_time_icon, UI_SX(626) + 35, HY(58));
    lv_obj_set_style_image_recolor_opa(s_time_icon, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_time_icon, LV_OBJ_FLAG_CLICKABLE);
    s_status = make_label(scr, &lv_font_montserrat_14, COL_DIM, UI_SX(626) + 68, HY(61));
    // Generous hit area: the callsign and grid both open the editor.
    lv_obj_t *hit = lv_obj_create(scr);
    lv_obj_remove_style_all(hit);
    lv_obj_set_size(hit, DISPLAY_W - UI_SX(626), HY(55));
    lv_obj_set_pos(hit, UI_SX(626), 0);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(hit, lv_color_hex(0x203048), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(hit, LV_OPA_50, LV_STATE_PRESSED);
    lv_obj_add_event_cb(hit, open_editor, LV_EVENT_CLICKED, NULL);
    // Battery gauge in the top-right corner, right-aligned so it grows leftward.
    s_batt = make_label(scr, &lv_font_montserrat_14, COL_GOOD, 0, 0);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -8, HY(6));
    lv_obj_add_flag(s_batt, LV_OBJ_FLAG_HIDDEN);
    // WSJT-X badge at the end of the grid line (on top of the editor's hit area).
    s_wsjtx_badge = lv_obj_create(scr);
    lv_obj_remove_style_all(s_wsjtx_badge);
    lv_obj_set_size(s_wsjtx_badge, 54, 22);
    lv_obj_set_pos(s_wsjtx_badge, DISPLAY_W - 60, HY(37));
    lv_obj_set_style_radius(s_wsjtx_badge, 6, 0);
    lv_obj_set_style_bg_opa(s_wsjtx_badge, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_wsjtx_badge, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_wsjtx_badge, open_wsjtx_page, LV_EVENT_CLICKED, NULL);
    s_wsjtx_lbl = lv_label_create(s_wsjtx_badge);
    lv_obj_set_style_text_font(s_wsjtx_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_wsjtx_lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_center(s_wsjtx_lbl);

    s_map_img = lv_image_create(scr);
    lv_obj_set_pos(s_map_img, 0, MAP_Y);
    greyline_render(s_map_px, false, 0, 0);
    lv_image_set_src(s_map_img, &s_map_dsc);

    s_sun = make_dot(scr, 18, 0xFFE14D, 0xFF8C1A);
    lv_obj_add_flag(s_sun, LV_OBJ_FLAG_HIDDEN);

    s_de = make_dot(scr, 10, 0xFF3B3B, 0xFFFFFF);
    s_de_label = make_label(scr, &lv_font_montserrat_14, COL_TEXT, 0, 0);
    lv_obj_set_style_bg_color(s_de_label, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_de_label, LV_OPA_50, 0);
    lv_obj_set_style_pad_hor(s_de_label, 3, 0);

    build_strip(scr);
    build_bands(scr);
    build_psk(scr);
    build_layers(scr);
    build_dxp(scr);
    apply_station();

    // Swipe left/right between the clock and the other pages.
    pages_init(scr);
    page_dxlist_build();
    page_wsjtx_build();
    page_ota_build();
    page_sats_build();
    page_spacewx_build();
    page_bandplan_build();
    page_beacons_build();
    page_contests_build();
    // The radar page is left out for now: on the 1024x600 panel, scaling its animated GIF every frame
    // can't keep up (watchdog, teal flashes). page_radar.c / radar.c stay for when it's reworked.
    // page_radar_build();
    page_gps_build();
    page_settings_build();
    pages_finish();

#if SHOW_COLOUR_TEST
    show_colour_test();
#endif
    lv_timer_create(tick_cb, 200, NULL);
    lvgl_port_unlock();
    return ESP_OK;
}
