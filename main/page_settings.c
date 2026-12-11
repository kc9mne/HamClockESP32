// Page: settings (time zone, 12/24-hour clock, km or miles, brightness and night dimming).

#include <stdio.h>
#include <string.h>

#include "battery.h"
#include "display.h"
#include "fwupdate.h"
#include "health.h"
#include "icons.h"
#include "net.h"
#include "pages.h"
#include "settings.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_BTN  0x223047
#define COL_ON   0x2E7DBA

#define RX     UI_SX(372)   // right column: captions
#define CX     UI_SX(548)   // right column: controls
#define ROW(i) (UI_SY(50) + (i) * UI_SY(56))

static lv_obj_t *s_roller, *s_h24, *s_h12, *s_km, *s_mi, *s_bri, *s_bri_val, *s_dim, *s_dimb, *s_dimb_val, *s_info;
static lv_obj_t *s_restart, *s_fw_status, *s_fw_btn, *s_fw_btn_lbl, *s_overlay, *s_overlay_lbl, *s_overlay_bar;
static lv_timer_t *s_timer, *s_overlay_timer;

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

// Firmware: what's running, what's on GitHub, and one button that checks or installs.
static bool s_fw_need_wifi;   // "Check for update" was tapped without a network

static void fw_show(void)
{
    fw_state_t st = fwupdate_state();
    bool online = net_state() == NET_CONNECTED;
    if (online) s_fw_need_wifi = false;
    const char *run = fwupdate_running(), *latest = fwupdate_latest();
    uint32_t colour = COL_DIM;
    if (s_fw_need_wifi) {
        lv_label_set_text_fmt(s_fw_status, "Running %s\nWi-Fi is required", run);
        colour = 0xFFD24A;
    } else {
        switch (st) {
        case FW_IDLE: lv_label_set_text_fmt(s_fw_status, "Running %s", run); break;
        case FW_CHECKING: lv_label_set_text_fmt(s_fw_status, "Running %s\nchecking GitHub...", run); break;
        case FW_UP_TO_DATE: lv_label_set_text_fmt(s_fw_status, "Running %s\nup to date (latest %s)", run, latest); break;
        case FW_AVAILABLE:
            lv_label_set_text_fmt(s_fw_status, "Running %s\n%s is available", run, latest);
            colour = 0x5CE06A;
            break;
        case FW_FAILED:
            lv_label_set_text_fmt(s_fw_status, "Running %s\n%s", run, fwupdate_error());
            colour = 0xFFD24A;
            break;
        default: lv_label_set_text_fmt(s_fw_status, "Running %s\ninstalling %s...", run, latest); break;
        }
    }
    lv_obj_set_style_text_color(s_fw_status, lv_color_hex(colour), 0);
    if (st == FW_AVAILABLE) lv_label_set_text_fmt(s_fw_btn_lbl, "Install %s", latest);
    else lv_label_set_text(s_fw_btn_lbl, "Check for update");
    if (st == FW_CHECKING || st == FW_INSTALLING || st == FW_REBOOTING) lv_obj_add_state(s_fw_btn, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_fw_btn, LV_STATE_DISABLED);
}

static void info(lv_timer_t *t)
{
    const char *ip = net_ip();
    char bat[48] = "";
    battery_t b = battery_get();
    if (b.present) snprintf(bat, sizeof(bat), "      Battery %d.%02d V, %d%% (state %u)", b.mv / 1000, b.mv % 1000 / 10, b.percent, b.state);
    lv_label_set_text_fmt(s_info, "Callsign and grid: tap them on the clock page.      %s%s%s",
                          ip[0] ? "IP " : "Wi-Fi not connected", ip, bat);
    fw_show();

    char why[96], when[40] = "";
    time_t at;
    if (health_last(why, sizeof(why), &at)) {
        if (at) {
            struct tm tm;
            char hm[16];
            localtime_r(&at, &tm);
            settings_fmt_hm(hm, sizeof(hm), at);
            strftime(when, sizeof(when), "%d %b ", &tm);
            strlcat(when, hm, sizeof(when));
        }
        lv_label_set_text_fmt(s_restart, "Last unexpected restart%s%s:\n%s", when[0] ? ", " : "", when, why);
    } else {
        lv_label_set_text(s_restart, "No unexpected restarts.");
    }
}

// Full-screen notice while an update downloads, so nobody unplugs it or wonders why it froze.
static void overlay_poll(lv_timer_t *t)
{
    fw_state_t st = fwupdate_state();
    if (st == FW_FAILED || st == FW_AVAILABLE || st == FW_UP_TO_DATE) {
        lv_timer_delete(s_overlay_timer);
        s_overlay_timer = NULL;
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
        fw_show();
        return;
    }
    int pct = fwupdate_progress();
    lv_bar_set_value(s_overlay_bar, pct, LV_ANIM_OFF);
    if (st == FW_REBOOTING) lv_label_set_text_fmt(s_overlay_lbl, "Installed %s\nRestarting...", fwupdate_latest());
    else lv_label_set_text_fmt(s_overlay_lbl, "Updating to %s   %d%%\nPlease don't unplug the clock", fwupdate_latest(), pct);
}

static void on_fw_btn(lv_event_t *e)
{
    if (net_state() != NET_CONNECTED) {
        s_fw_need_wifi = true;
        fw_show();
        return;
    }
    if (fwupdate_state() != FW_AVAILABLE) {
        fwupdate_check_now();
        fw_show();
        return;
    }
    fwupdate_install();
    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);   // swallow taps and swipes meanwhile
    s_overlay_lbl = label(s_overlay, &lv_font_montserrat_30, COL_TEXT, 0, 0, "Starting download...");
    lv_obj_set_style_text_align(s_overlay_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_overlay_lbl, LV_ALIGN_CENTER, 0, -40);
    s_overlay_bar = lv_bar_create(s_overlay);
    lv_obj_set_size(s_overlay_bar, 500, 18);
    lv_obj_align(s_overlay_bar, LV_ALIGN_CENTER, 0, 40);
    lv_obj_set_style_bg_color(s_overlay_bar, lv_color_hex(COL_BTN), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_overlay_bar, lv_color_hex(COL_ON), LV_PART_INDICATOR);
    s_overlay_timer = lv_timer_create(overlay_poll, 300, NULL);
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

// ---- Pages dialog: start page and which pages are on ----

static lv_obj_t *s_pg_dlg, *s_pg_home[16], *s_pg_sw[16];

static void pg_refresh(void)
{
    for (int i = 0; i < pages_count() && i < 16; i++) {
        set_checked(s_pg_home[i], i == pages_home());
        set_checked(s_pg_sw[i], pages_is_on(i));
        if (pages_is_locked(i)) lv_obj_add_state(s_pg_sw[i], LV_STATE_DISABLED);
        else lv_obj_remove_state(s_pg_sw[i], LV_STATE_DISABLED);
    }
}

static void on_pg_home(lv_event_t *e)
{
    pages_set_home((int)(intptr_t)lv_event_get_user_data(e));
    pg_refresh();
}

static void on_pg_switch(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    pages_set_on(i, lv_obj_has_state(s_pg_sw[i], LV_STATE_CHECKED));
    pg_refresh();
}

static void close_pages(lv_event_t *e)
{
    if (s_pg_dlg) lv_obj_delete_async(s_pg_dlg);
    s_pg_dlg = NULL;
}

static void open_pages(lv_event_t *e)
{
    if (s_pg_dlg) return;
    s_pg_dlg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_pg_dlg);
    lv_obj_set_size(s_pg_dlg, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(s_pg_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_pg_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(s_pg_dlg, LV_OBJ_FLAG_CLICKABLE);   // swallow taps behind the panel

    lv_obj_t *p = lv_obj_create(s_pg_dlg);
    lv_obj_set_size(p, UI_SX(560), DISPLAY_H - 24);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x16213A), 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    label(p, &lv_font_montserrat_20, COL_TEXT, 16, 12, "Pages");
    lv_obj_t *hint = label(p, &lv_font_montserrat_14, COL_DIM, 16, 50, "Start: shown at power-up.  Off: skipped when swiping.");
    lv_obj_set_width(hint, UI_SX(560) - 32);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_DOT);
    lv_obj_t *done = lv_button_create(p);
    lv_obj_set_size(done, 100, 40);
    lv_obj_align(done, LV_ALIGN_TOP_RIGHT, -12, 8);
    lv_obj_set_style_bg_color(done, lv_color_hex(COL_ON), 0);
    lv_obj_set_style_shadow_width(done, 0, 0);
    lv_obj_t *dt = lv_label_create(done);
    lv_label_set_text(dt, "Done");
    lv_obj_center(dt);
    lv_obj_add_event_cb(done, close_pages, LV_EVENT_CLICKED, NULL);

    // The rows scroll if they don't all fit (5" panel).
    lv_obj_t *list = lv_obj_create(p);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, 0, 74);
    lv_obj_set_size(list, UI_SX(560), DISPLAY_H - 24 - 74 - 8);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_GESTURE_BUBBLE);
    const int row = 44, w = UI_SX(560);
    for (int i = 0; i < pages_count() && i < 16; i++) {
        int y = i * row;
        label(list, &lv_font_montserrat_20, COL_TEXT, 16, y + 8, pages_name(i));
        lv_obj_t *b = s_pg_home[i] = lv_button_create(list);
        lv_obj_set_size(b, 84, 34);
        lv_obj_set_pos(b, w - 190, y + 3);
        lv_obj_set_style_bg_color(b, lv_color_hex(COL_BTN), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(COL_ON), LV_STATE_CHECKED);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_t *t = lv_label_create(b);
        lv_label_set_text(t, "Start");
        lv_obj_center(t);
        lv_obj_add_event_cb(b, on_pg_home, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *sw = s_pg_sw[i] = lv_switch_create(list);
        lv_obj_set_size(sw, 64, 34);
        lv_obj_set_pos(sw, w - 88, y + 3);
        lv_obj_set_style_bg_color(sw, lv_color_hex(COL_BTN), 0);
        lv_obj_set_style_bg_color(sw, lv_color_hex(COL_ON), LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_set_style_opa(sw, LV_OPA_50, LV_STATE_DISABLED);
        lv_obj_add_event_cb(sw, on_pg_switch, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
    }
    pg_refresh();
}

static void on_show(void)
{
    show();
    info(NULL);
    s_timer = lv_timer_create(info, 2000, NULL);
}

static void on_hide(void)
{
    close_pages(NULL);
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

void page_settings_build(void)
{
    lv_obj_t *scr = pages_add("settings", "Settings", on_show, on_hide);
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
    lv_roller_set_visible_row_count(s_roller, DISPLAY_H > 480 ? 12 : 9);
    lv_obj_set_width(s_roller, UI_SX(320));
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
    label(scr, &lv_font_montserrat_14, COL_DIM, RX, ROW(4) + 44, "Night: sun more than 6\xC2\xB0 below the horizon at your grid.");

    label(scr, &lv_font_montserrat_20, COL_TEXT, RX, ROW(5) + 22, "Firmware");
    s_fw_status = label(scr, &lv_font_montserrat_14, COL_DIM, RX, ROW(5) + 48, "");
    s_fw_btn = lv_button_create(scr);
    lv_obj_set_size(s_fw_btn, 224, 40);
    lv_obj_set_pos(s_fw_btn, CX, ROW(5) + 16);
    lv_obj_set_style_bg_color(s_fw_btn, lv_color_hex(COL_BTN), 0);
    lv_obj_set_style_shadow_width(s_fw_btn, 0, 0);
    s_fw_btn_lbl = lv_label_create(s_fw_btn);
    lv_obj_center(s_fw_btn_lbl);
    lv_obj_add_event_cb(s_fw_btn, on_fw_btn, LV_EVENT_CLICKED, NULL);

    lv_obj_t *pg = lv_button_create(scr);
    lv_obj_set_size(pg, 150, 40);
    lv_obj_set_pos(pg, 16, DISPLAY_H - 136);
    lv_obj_set_style_bg_color(pg, lv_color_hex(COL_BTN), 0);
    lv_obj_set_style_shadow_width(pg, 0, 0);
    lv_obj_t *pgl = lv_label_create(pg);
    lv_label_set_text(pgl, LV_SYMBOL_LIST "  Pages...");
    lv_obj_center(pgl);
    lv_obj_add_event_cb(pg, open_pages, LV_EVENT_CLICKED, NULL);

    // Credits: ShackClock by KC9MNE (tiger) and KO7TER (otter).
    lv_obj_t *cr = lv_obj_create(scr);
    lv_obj_remove_style_all(cr);
    lv_obj_set_size(cr, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_pos(cr, RX, DISPLAY_H - 74);   // under the firmware status, above the info line
    lv_obj_set_flex_flow(cr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cr, 6, 0);
    lv_obj_remove_flag(cr, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_text_font(cr, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(cr, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(lv_label_create(cr), "ShackClock by");
    static const struct { const lv_image_dsc_t *icon; uint32_t colour; const char *call; } who[] = {
        {&icon_tiger, 0xFF9A2E, "KC9MNE"},
        {&icon_otter, 0xC08850, "KO7TER"},
    };
    for (int i = 0; i < 2; i++) {
        if (i) lv_label_set_text(lv_label_create(cr), " & ");
        lv_obj_t *im = lv_image_create(cr);
        lv_image_set_src(im, who[i].icon);
        lv_obj_set_style_image_recolor(im, lv_color_hex(who[i].colour), 0);
        lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
        lv_obj_t *l = lv_label_create(cr);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(who[i].colour), 0);
        lv_label_set_text(l, who[i].call);
    }

    s_restart = label(scr, &lv_font_montserrat_14, COL_DIM, 18, DISPLAY_H - 84, "");
    lv_obj_set_width(s_restart, UI_SX(340));
    lv_label_set_long_mode(s_restart, LV_LABEL_LONG_WRAP);

    s_info = label(scr, &lv_font_montserrat_14, COL_DIM, 18, DISPLAY_H - 44, "");
}
