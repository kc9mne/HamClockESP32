// Page: NWS NEXRAD radar loop from the site nearest the station grid.

#include <stdio.h>
#include <time.h>

#include "display.h"
#include "esp_heap_caps.h"
#include "pages.h"
#include "radar.h"
#include "station.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_WARN 0xFFD24A

// The 600x550 loop scaled to the full screen height.
#define IMG_H DISPLAY_H
#define IMG_W (600 * DISPLAY_H / 550)
#define IMG_X (DISPLAY_W - IMG_W)

static lv_obj_t *s_gif, *s_site, *s_dist, *s_updated, *s_status, *s_placeholder;
static lv_timer_t *s_timer;
static lv_image_dsc_t s_dsc;
static uint8_t *s_shown;          // GIF bytes the widget is currently playing
static time_t s_shown_at;

static void poll(lv_timer_t *t)
{
    double km;
    const nexrad_site_t *site = radar_site(&km);
    if (site) {
        lv_label_set_text_fmt(s_site, "%s  %s", site->id, site->name);
        lv_label_set_text_fmt(s_dist, "%d km from %.4s", (int)(km + 0.5), station_grid());
    }

    uint8_t *data;
    size_t len;
    time_t at;
    const char *id;
    if (radar_take(&data, &len, &at, &id)) {
        s_dsc = (lv_image_dsc_t){
            .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RAW},
            .data_size = len,
            .data = data,
        };
        lv_gif_set_src(s_gif, &s_dsc);   // the widget decodes from these bytes, so keep them
        if (s_shown) heap_caps_free(s_shown);
        s_shown = data;
        s_shown_at = at;
        lv_obj_add_flag(s_placeholder, LV_OBJ_FLAG_HIDDEN);
    }

    if (s_shown_at) {
        struct tm l;
        localtime_r(&s_shown_at, &l);
        lv_label_set_text_fmt(s_updated, "Downloaded %02d:%02d", l.tm_hour, l.tm_min);
    }
    switch (radar_state()) {
    case RADAR_LOADING: lv_label_set_text(s_status, "Downloading..."); break;
    case RADAR_FAILED: lv_label_set_text(s_status, "Download failed;\nretrying shortly"); break;
    default: lv_label_set_text(s_status, ""); break;
    }
}

static void on_show(void)
{
    radar_set_active(true);
    if (s_shown) lv_gif_resume(s_gif);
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
    lv_obj_set_width(l, IMG_X - 28);
    lv_label_set_text(l, text);
    return l;
}

void page_radar_build(void)
{
    lv_obj_t *scr = pages_add(on_show, on_hide);

    label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 12, "Weather radar");
    s_site = label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 52, "");
    s_dist = label(scr, &lv_font_montserrat_14, COL_DIM, 16, 80, "");
    s_updated = label(scr, &lv_font_montserrat_14, COL_DIM, 16, 112, "");
    s_status = label(scr, &lv_font_montserrat_14, COL_WARN, 16, 136, "");
    label(scr, &lv_font_montserrat_14, COL_DIM, 16, 300,
          "NWS NEXRAD loop, about the last hour. Refreshes every 5 minutes while this page is open.");

    lv_obj_t *b = lv_button_create(scr);
    lv_obj_set_size(b, 120, 40);
    lv_obj_set_pos(b, 16, 190);
    lv_obj_t *t = lv_label_create(b);
    lv_label_set_text(t, LV_SYMBOL_REFRESH " Refresh");
    lv_obj_center(t);
    lv_obj_add_event_cb(b, on_refresh, LV_EVENT_CLICKED, NULL);

    s_placeholder = label(scr, &lv_font_montserrat_20, COL_DIM, IMG_X + 150, IMG_H / 2 - 10, "Loading radar...");
    s_gif = lv_gif_create(scr);
    lv_obj_set_pos(s_gif, IMG_X, 0);
    lv_obj_set_size(s_gif, IMG_W, IMG_H);
    lv_image_set_inner_align(s_gif, LV_IMAGE_ALIGN_STRETCH);
}
