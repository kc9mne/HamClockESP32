// Page: space-weather history charts (Kp, solar flux, X-ray, solar wind, Bz).

#include <math.h>
#include <stdio.h>

#include "display.h"
#include "pages.h"
#include "swx.h"
#include "ui.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_GOOD 0x5CE06A
#define COL_WARN 0xFFD24A
#define COL_BAD  0xFF5A5A
#define COL_LINE 0x5CD0FF
#define COL_BOX  0x101A2E

static swx_t s_d;
static uint32_t s_gen = UINT32_MAX;
static lv_timer_t *s_timer;

static lv_obj_t *s_kp_bar[SWX_KP_N], *s_kp_box, *s_kp_val;
static lv_obj_t *s_sfi_chart, *s_xray_chart, *s_wind_chart, *s_bz_chart;
static lv_chart_series_t *s_sfi_ser, *s_xray_ser, *s_wind_ser, *s_bz_ser;
static lv_obj_t *s_sfi_val, *s_xray_val, *s_wind_val, *s_bz_val, *s_age;

#define KP_X UI_SX(10)
#define KP_Y UI_SY(40)
#define KP_W UI_SX(385)
#define KP_H UI_SY(190)
#define KP_PLOT_Y (KP_Y + 24)
#define KP_PLOT_H (KP_H - 34)

static lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, const char *t)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, t);
    return l;
}

static lv_obj_t *box(lv_obj_t *scr, int x, int y, int w, int h, const char *title, lv_obj_t **value)
{
    lv_obj_t *b = lv_obj_create(scr);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(COL_BOX), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    label(b, &lv_font_montserrat_14, COL_DIM, 8, 4, title);
    *value = label(b, &lv_font_montserrat_14, COL_TEXT, 0, 4, "");
    lv_obj_align(*value, LV_ALIGN_TOP_RIGHT, -8, 4);
    return b;
}

static lv_obj_t *chart(lv_obj_t *parent, int n, int lo, int hi, int hdiv, lv_chart_series_t **ser, uint32_t colour)
{
    lv_obj_t *c = lv_chart_create(parent);
    lv_obj_update_layout(parent);   // sizes aren't computed until layout runs
    lv_obj_set_size(c, lv_obj_get_width(parent) - 16, lv_obj_get_height(parent) - 30);
    lv_obj_set_pos(c, 8, 24);
    lv_chart_set_type(c, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(c, n);
    lv_chart_set_range(c, LV_CHART_AXIS_PRIMARY_Y, lo, hi);
    lv_chart_set_div_line_count(c, hdiv, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_pad_all(c, 2, 0);
    lv_obj_set_style_line_color(c, lv_color_hex(0x2A3A55), LV_PART_MAIN);
    lv_obj_set_style_line_width(c, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(c, 0, 0, LV_PART_INDICATOR);   // no dots on the points
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    *ser = lv_chart_add_series(c, lv_color_hex(colour), LV_CHART_AXIS_PRIMARY_Y);
    return c;
}

static void fill(lv_obj_t *c, lv_chart_series_t *ser, const float *v, int n, float scale, float offset)
{
    for (int i = 0; i < n; i++) {
        lv_chart_set_value_by_id(c, ser, i, isnan(v[i]) ? LV_CHART_POINT_NONE : (int32_t)lroundf((v[i] + offset) * scale));
    }
    lv_chart_refresh(c);
}

static float latest(const float *v, int n)
{
    for (int i = n - 1; i >= 0; i--) if (!isnan(v[i])) return v[i];
    return NAN;
}

static void redraw(void)
{
    // Kp: bars, coloured like the clock page's strip.
    for (int i = 0; i < SWX_KP_N; i++) {
        float kp = s_d.kp[i];
        int h = isnan(kp) ? 0 : (int)(kp / 9.0f * KP_PLOT_H);
        if (h < 2 && !isnan(kp)) h = 2;
        lv_obj_set_height(s_kp_bar[i], h);
        lv_obj_set_y(s_kp_bar[i], KP_PLOT_Y - KP_Y + KP_PLOT_H - h);
        lv_obj_set_style_bg_color(s_kp_bar[i], lv_color_hex(kp >= 5 ? COL_BAD : kp >= 4 ? COL_WARN : COL_GOOD), 0);
    }
    float kp = latest(s_d.kp, SWX_KP_N);
    if (!isnan(kp)) ui_label_printf(s_kp_val, "now %.1f", kp);

    // SFI: auto-range around the data.
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < SWX_SFI_N; i++) {
        if (isnan(s_d.sfi[i])) continue;
        lo = fminf(lo, s_d.sfi[i]);
        hi = fmaxf(hi, s_d.sfi[i]);
    }
    if (hi > lo) lv_chart_set_range(s_sfi_chart, LV_CHART_AXIS_PRIMARY_Y, (int32_t)(lo - 10), (int32_t)(hi + 10));
    fill(s_sfi_chart, s_sfi_ser, s_d.sfi, SWX_SFI_N, 1, 0);
    float sfi = latest(s_d.sfi, SWX_SFI_N);
    if (!isnan(sfi)) ui_label_printf(s_sfi_val, "%.0f   range %.0f-%.0f", sfi, lo, hi);

    // X-ray: log10 flux, scaled so each flare class (A..X) is 100 units.
    fill(s_xray_chart, s_xray_ser, s_d.xray_log, SWX_XRAY_N, 100, 9);
    float xr = latest(s_d.xray_log, SWX_XRAY_N);
    if (!isnan(xr)) {
        static const char cls[] = "ABCMX";
        int c = (int)floorf(xr) + 8;
        if (c < 0) c = 0;
        if (c > 4) c = 4;
        float mant = powf(10, xr - (c - 8));
        ui_label_printf(s_xray_val, "%c%.1f", cls[c], mant);
        lv_obj_set_style_text_color(s_xray_val, lv_color_hex(c >= 4 ? COL_BAD : c == 3 ? COL_WARN : COL_GOOD), 0);
    }

    fill(s_wind_chart, s_wind_ser, s_d.wind, SWX_WIND_N, 1, 0);
    float w = latest(s_d.wind, SWX_WIND_N);
    if (!isnan(w)) ui_label_printf(s_wind_val, "%.0f km/s", w);

    fill(s_bz_chart, s_bz_ser, s_d.bz, SWX_WIND_N, 10, 0);
    float bz = latest(s_d.bz, SWX_WIND_N);
    if (!isnan(bz)) {
        lv_label_set_text_fmt(s_bz_val, "%+.1f nT", bz);
        lv_obj_set_style_text_color(s_bz_val, lv_color_hex(bz <= -10 ? COL_BAD : bz < 0 ? COL_WARN : COL_GOOD), 0);
    }

    if (isnan(latest(s_d.wind, SWX_WIND_N))) {
        lv_label_set_text(s_wind_val, "loading...");
        lv_label_set_text(s_bz_val, "loading...");
    }
    if (s_d.updated) {
        struct tm u;
        gmtime_r(&s_d.updated, &u);
        lv_label_set_text_fmt(s_age, "NOAA SWPC   updated %02d:%02dZ", u.tm_hour, u.tm_min);
    }
}

static void poll(lv_timer_t *t)
{
    if (swx_generation() == s_gen) return;
    swx_get(&s_d);
    s_gen = s_d.generation;
    redraw();
}

static void on_show(void)
{
    swx_set_active(true);
    poll(NULL);
    s_timer = lv_timer_create(poll, 2000, NULL);
}

static void on_hide(void)
{
    swx_set_active(false);
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

void page_spacewx_build(void)
{
    lv_obj_t *scr = pages_add("spacewx", "Space weather", on_show, on_hide);
    label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 10, "Space weather");
    s_age = label(scr, &lv_font_montserrat_14, COL_DIM, 0, 14, "waiting for NOAA data...");
    lv_obj_align(s_age, LV_ALIGN_TOP_RIGHT, -16, 14);

    // Kp, last 3 days: bars, with a dashed line at Kp 5 (geomagnetic storm).
    s_kp_box = box(scr, KP_X, KP_Y, KP_W, KP_H, "Kp  (3 days)", &s_kp_val);
    int bw = (KP_W - 16) / SWX_KP_N;
    for (int i = 0; i < SWX_KP_N; i++) {
        s_kp_bar[i] = lv_obj_create(s_kp_box);
        lv_obj_remove_style_all(s_kp_bar[i]);
        lv_obj_set_style_bg_opa(s_kp_bar[i], LV_OPA_COVER, 0);
        lv_obj_set_pos(s_kp_bar[i], 8 + i * bw, KP_PLOT_Y - KP_Y + KP_PLOT_H);
        lv_obj_set_size(s_kp_bar[i], bw - 3, 0);
        lv_obj_remove_flag(s_kp_bar[i], LV_OBJ_FLAG_CLICKABLE);
    }
    int storm_y = KP_PLOT_Y - KP_Y + KP_PLOT_H - 5 * KP_PLOT_H / 9;
    for (int x = 8; x < KP_W - 8; x += 8) {
        lv_obj_t *dash = lv_obj_create(s_kp_box);
        lv_obj_remove_style_all(dash);
        lv_obj_set_style_bg_opa(dash, LV_OPA_70, 0);
        lv_obj_set_style_bg_color(dash, lv_color_hex(COL_BAD), 0);
        lv_obj_set_pos(dash, x, storm_y);
        lv_obj_set_size(dash, 4, 1);
    }
    label(s_kp_box, &lv_font_montserrat_14, COL_BAD, KP_W - 60, storm_y - 18, "storm");

    lv_obj_t *b = box(scr, UI_SX(405), KP_Y, UI_SX(385), KP_H, "Solar flux  (30 days)", &s_sfi_val);
    s_sfi_chart = chart(b, SWX_SFI_N, 60, 200, 4, &s_sfi_ser, COL_LINE);

    // X-ray: one division per flare class.
    b = box(scr, UI_SX(10), UI_SY(245), UI_SX(255), UI_SY(195), "X-ray  (6 h)", &s_xray_val);
    s_xray_chart = chart(b, SWX_XRAY_N, 0, 600, 7, &s_xray_ser, 0xFFB547);
    static const char *cls[] = {"X", "M", "C", "B", "A"};
    lv_obj_update_layout(s_xray_chart);
    int ph = lv_obj_get_height(s_xray_chart);
    for (int i = 0; i < 5; i++) {
        // Class letters sit inside the band they label (A = 1e-8..1e-7 etc.).
        int y = 24 + 2 + (ph - 4) * (i + 1) / 6 - (ph - 4) / 12 - 8;
        label(b, &lv_font_montserrat_14, COL_DIM, UI_SX(255) - 19, y, cls[i]);
    }

    b = box(scr, UI_SX(272), UI_SY(245), UI_SX(255), UI_SY(195), "Solar wind  (24 h)", &s_wind_val);
    s_wind_chart = chart(b, SWX_WIND_N, 250, 850, 7, &s_wind_ser, COL_LINE);

    // Bz x10 so tenths of a nT still move the line; zero is the middle division.
    b = box(scr, UI_SX(534), UI_SY(245), DISPLAY_W - 10 - UI_SX(534), UI_SY(195), "Bz  (24 h)", &s_bz_val);
    s_bz_chart = chart(b, SWX_WIND_N, -200, 200, 5, &s_bz_ser, 0xE040FB);
}
