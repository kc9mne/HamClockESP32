// Page: NWS radar loop at three zoom levels: nearest NEXRAD site, its regional mosaic, or the
// continental US.

#include <stdio.h>
#include <time.h>

#include "display.h"
#include "esp_heap_caps.h"
#include "pages.h"
#include "radar.h"
#include "station.h"
#include "settings.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_WARN 0xFFD24A

// The loop gets the whole screen (scaled to fit, never cropped); a translucent bar across the top
// holds the title, status and view buttons.
#define AREA_X 0
#define AREA_W DISPLAY_W
#define AREA_H DISPLAY_H
#define BAR_H  52

static lv_obj_t *s_gif, *s_title, *s_info, *s_placeholder, *s_view_btn[RADAR_VIEWS];
static lv_timer_t *s_timer;
static lv_image_dsc_t s_dsc;
static uint8_t *s_shown;          // GIF bytes the widget is currently playing
static time_t s_shown_at;
static radar_view_t s_shown_view = RADAR_VIEWS;

// Sizes the widget for the GIF (regional/local ~600x560, national 600x392). If it fits the
// screen it's shown at its own size: stretching means LVGL rescales every animation frame in
// software, which on the 1024x600 panel (code and frame buffer both in PSRAM) can't keep up, so
// the display task never idles and the panel misses refreshes (teal flashes). Only an image
// too big for the screen (the 560-high views on the 5") is scaled down.
static void fit(const uint8_t *gif)
{
    int w = gif[6] | gif[7] << 8, h = gif[8] | gif[9] << 8;
    if (w <= 0 || h <= 0) return;
    int dw = w, dh = h;
    bool scale = w > AREA_W || h > AREA_H;
    if (scale) {
        dw = AREA_W;
        dh = AREA_W * h / w;
        if (dh > AREA_H) {
            dh = AREA_H;
            dw = AREA_H * w / h;
        }
    }
    lv_image_set_inner_align(s_gif, scale ? LV_IMAGE_ALIGN_STRETCH : LV_IMAGE_ALIGN_CENTER);
    // LVGL only sets the scale for STRETCH; switching back to CENTER keeps the old stretch
    // factor (still a software transform every frame), so put it back to 1:1.
    if (!scale) lv_image_set_scale(s_gif, LV_SCALE_NONE);
    lv_obj_set_size(s_gif, dw, dh);
    lv_obj_set_pos(s_gif, AREA_X + (AREA_W - dw) / 2, (AREA_H - dh) / 2);
}

static void show_view_buttons(void)
{
    for (int i = 0; i < RADAR_VIEWS; i++) {
        if (i == (int)radar_view()) lv_obj_add_state(s_view_btn[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_view_btn[i], LV_STATE_CHECKED);
    }
}

static void poll(lv_timer_t *t)
{
    char name[48];
    radar_view_name(radar_view(), name, sizeof(name));
    lv_label_set_text_fmt(s_title, "Radar   %s", name);

    uint8_t *data;
    size_t len;
    time_t at;
    radar_view_t view;
    if (radar_take(&data, &len, &at, &view)) {
        s_dsc = (lv_image_dsc_t){
            .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RAW},
            .data_size = len,
            .data = data,
        };
        // Size the widget for the new image's shape first: LVGL works out the stretch factor when
        // the source is set, from the widget's laid-out size, so resizing afterwards (or before
        // the layout catches up) leaves the previous view's scale in place.
        fit(data);
        lv_obj_update_layout(s_gif);
        lv_gif_set_src(s_gif, &s_dsc);   // the widget decodes from these bytes, so keep them
        if (s_shown) heap_caps_free(s_shown);
        s_shown = data;
        s_shown_at = at;
        s_shown_view = view;
        lv_obj_add_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_gif, LV_OBJ_FLAG_HIDDEN);
    }

    // One status line: distance (local view), when it was downloaded, and any problem.
    char info[96] = "";
    size_t o = 0;
    double km;
    if (radar_view() == RADAR_LOCAL && radar_site(&km)) {
        o += snprintf(info + o, sizeof(info) - o, "%d %s from %.4s   ", settings_dist(km), settings_dist_unit(), station_grid());
    }
    if (s_shown && s_shown_view == radar_view()) {
        char hm[8];
        settings_fmt_hm(hm, sizeof(hm), s_shown_at);
        o += snprintf(info + o, sizeof(info) - o, "downloaded %s   ", hm);
    }
    radar_state_t st = radar_state();
    if (st == RADAR_LOADING) snprintf(info + o, sizeof(info) - o, "downloading...");
    else if (st == RADAR_FAILED) snprintf(info + o, sizeof(info) - o, "download failed, retrying");
    lv_label_set_text(s_info, info);
    lv_obj_set_style_text_color(s_info, lv_color_hex(st == RADAR_FAILED ? COL_WARN : COL_DIM), 0);
}

static void on_view(lv_event_t *e)
{
    radar_view_t v = (radar_view_t)(intptr_t)lv_event_get_user_data(e);
    if (v == radar_view()) return;
    radar_set_view(v);
    show_view_buttons();
    // Hide the old loop until the new view's arrives, so the title never mislabels it.
    lv_obj_add_flag(s_gif, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
    poll(NULL);
}

static void on_show(void)
{
    radar_set_active(true);
    if (s_shown) lv_gif_resume(s_gif);
    show_view_buttons();
    poll(NULL);
    s_timer = lv_timer_create(poll, 500, NULL);
}

static void on_hide(void)
{
    radar_set_active(false);
    if (s_shown) lv_gif_pause(s_gif);   // no point decoding frames nobody can see
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

static void on_refresh(lv_event_t *e)
{
    radar_refresh();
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

static lv_obj_t *button(lv_obj_t *p, const char *text, int x, int y, int w, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, w, 40);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x223047), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2E7DBA), LV_STATE_CHECKED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *t = lv_label_create(b);
    lv_label_set_text(t, text);
    lv_obj_center(t);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

void page_radar_build(void)
{
    lv_obj_t *scr = pages_add("radar", "Radar", on_show, on_hide);

    // The loop first, so the bar draws over it.
    s_placeholder = label(scr, &lv_font_montserrat_20, COL_DIM, DISPLAY_W / 2 - 70, DISPLAY_H / 2 - 10, "Loading radar...");
    s_gif = lv_gif_create(scr);
    lv_obj_set_pos(s_gif, AREA_X, 0);
    lv_obj_set_size(s_gif, AREA_W, AREA_H);
    lv_image_set_inner_align(s_gif, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_add_flag(s_gif, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, DISPLAY_W, BAR_H);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_80, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_title = label(bar, &lv_font_montserrat_20, COL_TEXT, 14, 5, "Radar");
    s_info = label(bar, &lv_font_montserrat_14, COL_DIM, 14, 31, "");
    static const char *names[RADAR_VIEWS] = {"Local", "Region", "US"};
    static const int widths[RADAR_VIEWS] = {72, 82, 56};
    int x = DISPLAY_W - 8 - 48 - 8;
    for (int i = RADAR_VIEWS - 1; i >= 0; i--) x -= widths[i] + 6;
    for (int i = 0; i < RADAR_VIEWS; i++) {
        s_view_btn[i] = button(bar, names[i], x, 6, widths[i], on_view, (void *)(intptr_t)i);
        x += widths[i] + 6;
    }
    button(bar, LV_SYMBOL_REFRESH, DISPLAY_W - 8 - 48, 6, 48, on_refresh, NULL);
}
