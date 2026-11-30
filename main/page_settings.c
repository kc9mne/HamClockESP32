// Page: settings (time zone, 12/24-hour clock, km or miles, brightness and night dimming).

#include <stdio.h>
#include <string.h>

#include "display.h"
#include "net.h"
#include "pages.h"
#include "settings.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_BTN  0x223047
#define COL_ON   0x2E7DBA

#define RX     372   // right column: captions
#define CX     548   // right column: controls
#define ROW(i) (50 + (i) * 56)

static lv_obj_t *s_roller, *s_h24, *s_h12, *s_km, *s_mi, *s_bri, *s_bri_val, *s_dim, *s_dimb, *s_dimb_val, *s_info;
static lv_timer_t *s_timer;

static lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, const char *text)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, text);
    return l;
}

static void set_checked(lv_obj_t *o, bool on)
{
    if (on) lv_obj_add_state(o, LV_STATE_CHECKED);
    else lv_obj_remove_state(o, LV_STATE_CHECKED);
}

static void show(void)
{
    lv_roller_set_selected(s_roller, settings_tz(), LV_ANIM_OFF);
    set_checked(s_h24, !settings_12h());
    set_checked(s_h12, settings_12h());
    set_checked(s_km, !settings_miles());
    set_checked(s_mi, settings_miles());
    lv_slider_set_value(s_bri, settings_brightness(), LV_ANIM_OFF);
    lv_label_set_text_fmt(s_bri_val, "%u%%", settings_brightness());
    set_checked(s_dim, settings_dim());
    lv_slider_set_value(s_dimb, settings_dim_brightness(), LV_ANIM_OFF);
    lv_label_set_text_fmt(s_dimb_val, "%u%%", settings_dim_brightness());
    if (settings_dim()) lv_obj_remove_state(s_dimb, LV_STATE_DISABLED);
    else lv_obj_add_state(s_dimb, LV_STATE_DISABLED);
}

static void info(lv_timer_t *t)
{
    const char *ip = net_ip();
    lv_label_set_text_fmt(s_info, "Callsign and grid: tap them on the clock page.      %s%s      Built " __DATE__,
                          ip[0] ? "IP " : "Wi-Fi not connected", ip);
}

static void on_tz(lv_event_t *e) { settings_set_tz(lv_roller_get_selected(s_roller)); }

static void on_choice(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target(e);
    if (b == s_h24 || b == s_h12) settings_set_12h(b == s_h12);
    else settings_set_miles(b == s_mi);
    show();
}

// While dragging, the backlight follows the slider so you can see the result; the value is
// saved (and the clock takes over the backlight again) when you let go.
static void on_slider(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target(e);
    int v = lv_slider_get_value(s);
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        lv_label_set_text_fmt(s == s_bri ? s_bri_val : s_dimb_val, "%d%%", v);
        display_set_backlight(v);
    } else if (s == s_bri) {
        settings_set_brightness(v);
    } else {
        settings_set_dim_brightness(v);
    }
}

static void on_dim(lv_event_t *e)
{
    settings_set_dim(lv_obj_has_state(s_dim, LV_STATE_CHECKED));
    show();
}

static lv_obj_t *choice(lv_obj_t *p, const char *text, int x, int y)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, 108, 40);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_style_bg_color(b, lv_color_hex(COL_BTN), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(COL_ON), LV_STATE_CHECKED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *t = lv_label_create(b);
    lv_label_set_text(t, text);
    lv_obj_center(t);
    lv_obj_add_event_cb(b, on_choice, LV_EVENT_CLICKED, NULL);
    return b;
}

static lv_obj_t *slider(lv_obj_t *p, int y, int min, lv_obj_t **val)
{
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_size(s, 170, 12);
    lv_obj_set_pos(s, CX + 6, y + 14);
    lv_slider_set_range(s, min, 100);
    lv_obj_set_ext_click_area(s, 16);
    lv_obj_set_style_bg_color(s, lv_color_hex(COL_BTN), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(COL_ON), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(COL_TEXT), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s, LV_OPA_40, LV_PART_INDICATOR | LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(s, LV_OPA_40, LV_PART_KNOB | LV_STATE_DISABLED);
    // Sideways drags move the slider, not the page.
    lv_obj_remove_flag(s, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s, on_slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s, on_slider, LV_EVENT_RELEASED, NULL);
    *val = label(p, &lv_font_montserrat_20, COL_TEXT, CX + 196, y + 8, "");
    return s;
}

static void on_show(void)
{
    show();
    info(NULL);
    s_timer = lv_timer_create(info, 2000, NULL);
}

static void on_hide(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

void page_settings_build(void)
{
    lv_obj_t *scr = pages_add(on_show, on_hide);
    label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 12, "Settings");

    // Time zone list
    label(scr, &lv_font_montserrat_14, COL_DIM, 18, 50, "Local time zone");
    static char opts[1024];
    size_t o = 0;
    for (int i = 0; i < settings_zone_count; i++) {
        o += snprintf(opts + o, sizeof(opts) - o, "%s%s", i ? "\n" : "", settings_zones[i].name);
    }
    s_roller = lv_roller_create(scr);
    lv_roller_set_options(s_roller, opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_roller, 9);
    lv_obj_set_width(s_roller, 320);
    lv_obj_set_pos(s_roller, 16, 72);
    lv_obj_set_style_text_font(s_roller, &lv_font_montserrat_20, 0);
    lv_obj_set_style_bg_color(s_roller, lv_color_hex(0x16213A), 0);
    lv_obj_set_style_text_color(s_roller, lv_color_hex(COL_DIM), 0);
    lv_obj_set_style_border_width(s_roller, 0, 0);
    lv_obj_set_style_bg_color(s_roller, lv_color_hex(COL_ON), LV_PART_SELECTED);
    lv_obj_set_style_text_color(s_roller, lv_color_hex(COL_TEXT), LV_PART_SELECTED);
    lv_obj_remove_flag(s_roller, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_roller, on_tz, LV_EVENT_VALUE_CHANGED, NULL);

    // Right column
    label(scr, &lv_font_montserrat_20, COL_TEXT, RX, ROW(0) + 8, "Local clock");
    s_h24 = choice(scr, "24 hour", CX, ROW(0));
    s_h12 = choice(scr, "12 hour", CX + 116, ROW(0));

    label(scr, &lv_font_montserrat_20, COL_TEXT, RX, ROW(1) + 8, "Distances");
    s_km = choice(scr, "km", CX, ROW(1));
    s_mi = choice(scr, "miles", CX + 116, ROW(1));

    label(scr, &lv_font_montserrat_20, COL_TEXT, RX, ROW(2) + 8, "Brightness");
    s_bri = slider(scr, ROW(2), 5, &s_bri_val);

    label(scr, &lv_font_montserrat_20, COL_TEXT, RX, ROW(3) + 8, "Dim at night");
    s_dim = lv_switch_create(scr);
    lv_obj_set_size(s_dim, 64, 34);
    lv_obj_set_pos(s_dim, CX + 6, ROW(3) + 3);
    lv_obj_set_style_bg_color(s_dim, lv_color_hex(COL_BTN), 0);
    lv_obj_set_style_bg_color(s_dim, lv_color_hex(COL_ON), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_dim, on_dim, LV_EVENT_VALUE_CHANGED, NULL);

    label(scr, &lv_font_montserrat_20, COL_TEXT, RX, ROW(4) + 8, "Night level");
    s_dimb = slider(scr, ROW(4), 1, &s_dimb_val);
    label(scr, &lv_font_montserrat_14, COL_DIM, RX, ROW(5) + 2,
          "Night is when the sun is more than 6\xC2\xB0 below\nthe horizon at your grid (after civil dusk).");

    s_info = label(scr, &lv_font_montserrat_14, COL_DIM, 18, DISPLAY_H - 44, "");
}
