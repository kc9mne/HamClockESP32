// Page: portable activations (POTA, SOTA, WWFF, IOTA, WWBOTA): who's on the air now, or the
// planned activations coming up, filterable by program.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "display.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "ota.h"
#include "pages.h"
#include "psk.h"
#include "settings.h"
#include "station.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_WARN 0xFFD24A
#define COL_NOW  0x4CC26A
#define MAX_ROWS 40
#define ROW_H    26
#define ALL      OTA_PROGS   // filter value: every program

// Column x positions: spots, then planned activations
enum { S_TIME = 0, S_PROG = 56, S_FREQ = 108, S_MODE = 190, S_CALL = 248, S_REF = 362, S_KM = 470, S_NAME = 526 };
enum { A_TIME = 0, A_PROG = 98, A_CALL = 150, A_REF = 264, A_KM = 372, A_NAME = 428, A_NOTE = 604 };

static lv_obj_t *s_list, *s_status, *s_hdr[2], *s_mode_btn[2], *s_filt_btn[OTA_PROGS + 1];
static lv_obj_t *s_km_hdr[2];
static lv_timer_t *s_timer;
static uint32_t s_gen = UINT32_MAX;
static ota_item_t *s_items;
static bool s_alerts;
static uint8_t s_filter = ALL;

static lv_obj_t *cell(lv_obj_t *row, int x, int w, uint32_t colour, const char *text)
{
    lv_obj_t *l = lv_label_create(row);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_obj_set_pos(l, x + 4, 5);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_label_set_text(l, text);
    return l;
}

static void km_cell(lv_obj_t *row, int x, const ota_item_t *p)
{
    double lat, lon;
    if (!p->has_loc || !station_latlon(&lat, &lon)) return;
    const double r = M_PI / 180.0;
    double c = sin(lat * r) * sin(p->lat * r) + cos(lat * r) * cos(p->lat * r) * cos((p->lon - lon) * r);
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", settings_dist(6371.0 * acos(c > 1 ? 1 : c < -1 ? -1 : c)));
    cell(row, x, 52, COL_DIM, buf);
}

static void rebuild(void)
{
    int max = s_alerts ? OTA_MAX_ALERTS : OTA_MAX_SPOTS;
    int total = ota_get(s_alerts, s_items, max);
    lv_obj_clean(s_list);
    time_t now = time(NULL);
    int shown = 0;
    for (int i = 0; i < total && shown < MAX_ROWS; i++) {
        const ota_item_t *p = &s_items[i];
        if (s_filter != ALL && !(p->progs & 1 << s_filter)) continue;
        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, DISPLAY_W - 20, ROW_H);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x16213A), 0);
        lv_obj_set_style_bg_opa(row, shown % 2 ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        shown++;

        // Filtering on one program shows that program's tag even if another ref came first.
        int prog = s_filter != ALL ? s_filter : p->prog;
        char buf[24];
        struct tm u;
        gmtime_r(&p->t, &u);
        if (!s_alerts) {
            snprintf(buf, sizeof(buf), "%02d%02dZ", u.tm_hour, u.tm_min);
            cell(row, S_TIME, 52, COL_DIM, buf);
            cell(row, S_PROG, 50, ota_prog_colours[prog], ota_prog_names[prog]);
            snprintf(buf, sizeof(buf), "%lu", (unsigned long)p->freq_khz);
            cell(row, S_FREQ, 80, COL_TEXT, buf);
            cell(row, S_MODE, 56, COL_DIM, p->mode);
            cell(row, S_CALL, 112, psk_band_colours[p->band], p->call);
            cell(row, S_REF, 106, COL_TEXT, p->ref);
            km_cell(row, S_KM, p);
            cell(row, S_NAME, DISPLAY_W - 20 - S_NAME - 8, COL_DIM, p->name);
        } else {
            if (p->t <= now) {
                cell(row, A_TIME, 94, COL_NOW, "now");
            } else {
                static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
                snprintf(buf, sizeof(buf), "%d %s %02d%02dZ", u.tm_mday, mon[u.tm_mon], u.tm_hour, u.tm_min);
                cell(row, A_TIME, 94, COL_DIM, buf);
            }
            cell(row, A_PROG, 50, ota_prog_colours[prog], ota_prog_names[prog]);
            cell(row, A_CALL, 112, COL_TEXT, p->call);
            cell(row, A_REF, 106, COL_TEXT, p->ref);
            km_cell(row, A_KM, p);
            cell(row, A_NAME, A_NOTE - A_NAME - 6, COL_DIM, p->name);
            cell(row, A_NOTE, DISPLAY_W - 20 - A_NOTE - 8, COL_DIM, p->extra);
        }
    }

    char info[128];
    time_t at = ota_updated(s_alerts);
    if (!at) {
        lv_label_set_text(s_status, ota_failed(s_alerts) ? "download failed, retrying" : "downloading from spothole.app...");
    } else {
        char hm[8];
        settings_fmt_hm(hm, sizeof(hm), at);
        const char *what = s_alerts ? "planned activations" : "activators on the air (last hour)";
        int n = shown ? snprintf(info, sizeof(info), "%d %s", shown, what) : snprintf(info, sizeof(info), "no %s", what);
        if (shown == MAX_ROWS) n += snprintf(info + n, sizeof(info) - n, " (first %d)", MAX_ROWS);
        snprintf(info + n, sizeof(info) - n, "   updated %s%s   spothole.app", hm,
                 ota_failed(s_alerts) ? ", last try failed" : "");
        lv_label_set_text(s_status, info);
    }
    lv_obj_set_style_text_color(s_status, lv_color_hex(ota_failed(s_alerts) ? COL_WARN : COL_DIM), 0);
}

static void poll(lv_timer_t *t)
{
    uint32_t g = ota_generation();
    if (g == s_gen) return;
    // Don't yank the list out from under someone reading further down it.
    if (t && lv_obj_get_scroll_y(s_list) > 0) return;
    s_gen = g;
    rebuild();
}

static void show_state(void)
{
    for (int i = 0; i < 2; i++) {
        if (i == s_alerts) lv_obj_add_state(s_mode_btn[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_mode_btn[i], LV_STATE_CHECKED);
        if (i == s_alerts) lv_obj_remove_flag(s_hdr[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_hdr[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i <= OTA_PROGS; i++) {
        if (i == s_filter) lv_obj_add_state(s_filt_btn[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_filt_btn[i], LV_STATE_CHECKED);
    }
}

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "otam", s_alerts);
    nvs_set_u8(h, "otaf", s_filter);
    nvs_commit(h);
    nvs_close(h);
}

static void changed(void)
{
    save();
    show_state();
    lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
    s_gen = UINT32_MAX;
    poll(NULL);
}

static void on_mode(lv_event_t *e)
{
    s_alerts = (intptr_t)lv_event_get_user_data(e);
    changed();
}

static void on_filter(lv_event_t *e)
{
    s_filter = (intptr_t)lv_event_get_user_data(e);
    changed();
}

static void on_show(void)
{
    for (int i = 0; i < 2; i++) lv_label_set_text(s_km_hdr[i], settings_dist_unit());
    ota_set_active(true);
    s_gen = UINT32_MAX;
    poll(NULL);
    s_timer = lv_timer_create(poll, 2000, NULL);
}

static void on_hide(void)
{
    ota_set_active(false);
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

static lv_obj_t *button(lv_obj_t *p, const char *text, int x, int w, uint32_t colour, lv_event_cb_t cb, intptr_t user)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, w, 34);
    lv_obj_set_pos(b, x, 6);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x223047), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2E7DBA), LV_STATE_CHECKED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_t *t = lv_label_create(b);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(colour), 0);
    lv_label_set_text(t, text);
    lv_obj_center(t);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)user);
    return b;
}

// One row of column headings; returns a container so the two sets can be swapped.
static lv_obj_t *headings(lv_obj_t *scr, const int *xs, const char *const *names, int n, lv_obj_t **km)
{
    lv_obj_t *box = lv_obj_create(scr);
    lv_obj_remove_style_all(box);
    lv_obj_set_pos(box, 10, 46);
    lv_obj_set_size(box, DISPLAY_W - 20, 20);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < n; i++) {
        lv_obj_t *l = lv_label_create(box);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(COL_DIM), 0);
        lv_obj_set_pos(l, xs[i] + 4, 0);
        lv_label_set_text(l, names[i]);
        if (!strcmp(names[i], "km")) *km = l;
    }
    return box;
}

void page_ota_build(void)
{
    s_items = heap_caps_malloc(OTA_MAX_ALERTS * sizeof(ota_item_t), MALLOC_CAP_SPIRAM);
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "otam", &v) == ESP_OK) s_alerts = v != 0;
        if (nvs_get_u8(h, "otaf", &v) == ESP_OK && v <= ALL) s_filter = v;
        nvs_close(h);
    }

    lv_obj_t *scr = pages_add("ota", "Activations (POTA, SOTA...)", on_show, on_hide);
    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_pos(t, 16, 12);
    lv_label_set_text(t, "On the air");

    // [Now][Planned]   [All][POTA][SOTA][WWFF][IOTA][BOTA], right-aligned
    static const char *modes[2] = {"Now", "Planned"};
    static const int mode_w[2] = {58, 80};
    const int fw = 60, all_w = 44, gap = 6;
    int x = DISPLAY_W - 8 - (all_w + OTA_PROGS * (fw + gap)) - 14 - (mode_w[0] + mode_w[1] + gap);
    for (int i = 0; i < 2; i++) {
        s_mode_btn[i] = button(scr, modes[i], x, mode_w[i], COL_TEXT, on_mode, i);
        x += mode_w[i] + gap;
    }
    x += 14 - gap;
    s_filt_btn[ALL] = button(scr, "All", x, all_w, COL_TEXT, on_filter, ALL);
    x += all_w + gap;
    for (int i = 0; i < OTA_PROGS; i++) {
        s_filt_btn[i] = button(scr, ota_prog_names[i], x, fw, ota_prog_colours[i], on_filter, i);
        x += fw + gap;
    }

    static const int sx[] = {S_TIME, S_PROG, S_FREQ, S_MODE, S_CALL, S_REF, S_KM, S_NAME};
    static const char *const sn[] = {"UTC", "Prog", "kHz", "Mode", "Activator", "Ref", "km", "Name"};
    static const int ax[] = {A_TIME, A_PROG, A_CALL, A_REF, A_KM, A_NAME, A_NOTE};
    static const char *const an[] = {"Starts", "Prog", "Activator", "Ref", "km", "Name", "Freq / notes"};
    s_hdr[0] = headings(scr, sx, sn, 8, &s_km_hdr[0]);
    s_hdr[1] = headings(scr, ax, an, 7, &s_km_hdr[1]);

    // Scrolls vertically; sideways swipes still go to the page switcher.
    s_list = lv_obj_create(scr);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_pos(s_list, 10, 68);
    lv_obj_set_size(s_list, DISPLAY_W - 20, DISPLAY_H - 68 - 24);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_ACTIVE);

    s_status = lv_label_create(scr);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(COL_DIM), 0);
    lv_obj_set_pos(s_status, 16, DISPLAY_H - 20);
    lv_label_set_text(s_status, "");
    show_state();
}
