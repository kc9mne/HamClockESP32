// Page: contest calendar (WA7BNM), running ones first, then upcoming.

#include <stdio.h>
#include <time.h>

#include "contests.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "pages.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_GOOD 0x5CE06A
#define COL_WARN 0xFFD24A
#define ROW_H    30

static lv_obj_t *s_list, *s_status;
static lv_timer_t *s_timer;
static contest_t *s_items;

static lv_obj_t *cell(lv_obj_t *row, int x, int w, const lv_font_t *f, uint32_t colour, const char *text)
{
    lv_obj_t *l = lv_label_create(row);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_obj_set_pos(l, x, 6);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_label_set_text(l, text);
    return l;
}

static void rebuild(lv_timer_t *t)
{
    // Rebuild when the calendar changes, or every 30 s so the countdowns stay current.
    static uint32_t last_gen = UINT32_MAX;
    static time_t last_build;
    if (t && contests_generation() == last_gen && time(NULL) - last_build < 30) return;
    if (lv_obj_get_scroll_y(s_list) > 0) return;   // the user is reading further down
    last_gen = contests_generation();
    last_build = time(NULL);
    int n = contests_get(s_items, CONTEST_MAX);
    time_t now = time(NULL);
    lv_obj_clean(s_list);
    // Running contests first (the list is already sorted by start time).
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const contest_t *c = &s_items[i];
            if (c->running != (pass == 0)) continue;
            lv_obj_t *row = lv_obj_create(s_list);
            lv_obj_remove_style_all(row);
            lv_obj_set_size(row, DISPLAY_W - 20, ROW_H);
            lv_obj_set_style_bg_color(row, lv_color_hex(c->running ? 0x123A24 : 0x16213A), 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(row, 4, 0);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

            char status[24];
            uint32_t colour = COL_DIM;
            if (c->running) {
                long left = (long)(c->end - now) / 60;
                snprintf(status, sizeof(status), "ON  %ldh%02ldm left", left / 60, left % 60);
                colour = COL_GOOD;
            } else {
                long mins = (long)(c->start - now) / 60;
                if (mins < 24 * 60) {
                    snprintf(status, sizeof(status), "in %ldh%02ldm", mins / 60, mins % 60);
                    colour = mins < 60 ? COL_WARN : COL_TEXT;
                } else {
                    struct tm s;
                    gmtime_r(&c->start, &s);
                    strftime(status, sizeof(status), "%a %d %b", &s);
                }
            }
            cell(row, 8, 138, &lv_font_montserrat_14, colour, status);
            cell(row, 150, 330, &lv_font_montserrat_14, COL_TEXT, c->name);
            cell(row, 486, DISPLAY_W - 20 - 490, &lv_font_montserrat_14, COL_DIM, c->when);
        }
    }
    if (n) lv_label_set_text_fmt(s_status, "%d contests   WA7BNM calendar", n);
    else lv_label_set_text(s_status, "waiting for the calendar...");
}

static void on_show(void)
{
    rebuild(NULL);
    s_timer = lv_timer_create(rebuild, 2000, NULL);
}

static void on_hide(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

void page_contests_build(void)
{
    s_items = heap_caps_malloc(CONTEST_MAX * sizeof(contest_t), MALLOC_CAP_SPIRAM);
    lv_obj_t *scr = pages_add("contests", "Contests", on_show, on_hide);

    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_pos(t, 16, 10);
    lv_label_set_text(t, "Contests");
    s_status = lv_label_create(scr);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(s_status, "");
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -16, 14);

    s_list = lv_obj_create(scr);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_pos(s_list, 10, 44);
    lv_obj_set_size(s_list, DISPLAY_W - 20, DISPLAY_H - 44 - 24);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 3, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_ACTIVE);
}
