// Page: amateur satellites. Tap a row to show/hide it on the map; tap the Track column to make it
// the featured satellite (ground track + footprint on the map, next pass in the header).
//
// One lv_table rather than a widget per row: ~95 rows of separate objects would cost ~100 KB of
// internal RAM.

#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>

#include "display.h"
#include "esp_heap_caps.h"
#include "pages.h"
#include "settings.h"
#include "sat.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_GOOD 0x5CE06A
#define COL_WARN 0xFFD24A
#define COL_FEAT 0x5CD0FF

enum { C_MAP, C_NAME, C_PASS, C_TRACK, NCOLS };
// Row colour flags, stored per row in s_row_style.
enum { ST_NORMAL, ST_UP, ST_SOON, ST_NONE, ST_FEATURED };

static lv_obj_t *s_table, *s_status;
static lv_timer_t *s_timer;
static int *s_row_sat;          // table row (minus header) -> satellite index
static uint8_t *s_row_style;
static int s_rows;
static uint32_t s_gen = UINT32_MAX;
static time_t s_built;

typedef struct { int idx; sat_info_t info; } entry_t;

// Up now first, then by next rise; satellites with no pass today at the end.
static int cmp(const void *a, const void *b)
{
    const sat_info_t *x = &((const entry_t *)a)->info, *y = &((const entry_t *)b)->info;
    if (x->have_pass != y->have_pass) return x->have_pass ? -1 : 1;
    if (!x->have_pass) return strcasecmp(x->name, y->name);
    return x->pass.aos < y->pass.aos ? -1 : x->pass.aos > y->pass.aos;
}

static void rebuild(void)
{
    int n = sat_count();
    entry_t *e = heap_caps_malloc((n ? n : 1) * sizeof(entry_t), MALLOC_CAP_SPIRAM);
    if (!e) return;
    int m = 0, selected = 0;
    for (int i = 0; i < n; i++) {
        if (sat_info(i, &e[m].info)) {
            e[m].idx = i;
            selected += e[m].info.selected;
            m++;
        }
    }
    qsort(e, m, sizeof(entry_t), cmp);

    time_t now = time(NULL);
    lv_table_set_row_count(s_table, m + 1);
    for (int r = 0; r < m; r++) {
        const sat_info_t *s = &e[r].info;
        char buf[48];
        s_row_sat[r] = e[r].idx;
        lv_table_set_cell_value(s_table, r + 1, C_MAP, s->selected ? LV_SYMBOL_OK : "");
        lv_table_set_cell_value(s_table, r + 1, C_NAME, s->name);
        uint8_t st = ST_NORMAL;
        if (!s->have_pass) {
            snprintf(buf, sizeof(buf), "no pass over 10\xC2\xB0 today");
            st = ST_NONE;
        } else {
            char a[8], l[8];
            settings_fmt_hm(a, sizeof(a), s->pass.aos);
            settings_fmt_hm(l, sizeof(l), s->pass.los);
            long mins = (long)(s->pass.aos - now + 59) / 60;
            if (now >= s->pass.los) {
                snprintf(buf, sizeof(buf), "pass over, updating...");   // until sat.c recomputes
            } else if (now >= s->pass.aos) {
                snprintf(buf, sizeof(buf), "UP NOW   max %d\xC2\xB0   until %s", (int)(s->pass.max_el + 0.5f), l);
                st = ST_UP;
            } else if (mins < 60) {
                snprintf(buf, sizeof(buf), "%s   %d\xC2\xB0   in %ld min", a, (int)(s->pass.max_el + 0.5f), mins);
                st = ST_SOON;
            } else {
                snprintf(buf, sizeof(buf), "%s   %d\xC2\xB0   in %ldh%02ld", a, (int)(s->pass.max_el + 0.5f), mins / 60, mins % 60);
            }
        }
        lv_table_set_cell_value(s_table, r + 1, C_PASS, buf);
        lv_table_set_cell_value(s_table, r + 1, C_TRACK, s->featured ? LV_SYMBOL_GPS : "-");
        s_row_style[r] = s->featured ? ST_FEATURED : st;
    }
    s_rows = m;
    heap_caps_free(e);
    if (m) lv_label_set_text_fmt(s_status, "%d satellites   %d of %d on the map", m, selected, SAT_MAX_SEL);
    else lv_label_set_text(s_status, "waiting for orbit data...");
    s_built = now;
}

static void poll(lv_timer_t *t)
{
    // Rebuild on new data, and every 30 s so the countdowns move; not while scrolled down.
    if (sat_generation() == s_gen && time(NULL) - s_built < 30) return;
    if (lv_obj_get_scroll_y(s_table) > 0 && sat_generation() == s_gen) return;
    s_gen = sat_generation();
    rebuild();
}

static void on_click(lv_event_t *e)
{
    uint32_t row, col;
    lv_table_get_selected_cell(s_table, &row, &col);
    if (row == LV_TABLE_CELL_NONE || row == 0 || row > (uint32_t)s_rows) return;
    int idx = s_row_sat[row - 1];
    sat_info_t info;
    if (!sat_info(idx, &info)) return;

    if (col == C_TRACK) {
        sat_set_featured(idx);
    } else if (info.featured) {
        lv_label_set_text(s_status, "The tracked satellite always stays on the map");
        return;
    } else if (info.selected) {
        sat_set_selected(idx, false);
    } else {
        int on = 0;
        for (int i = 0; i < sat_count(); i++) {
            sat_info_t x;
            if (sat_info(i, &x)) on += x.selected;
        }
        if (on >= SAT_MAX_SEL) {
            lv_label_set_text_fmt(s_status, "Up to %d on the map; untick one first", SAT_MAX_SEL);
            return;
        }
        sat_set_selected(idx, true);
    }
    rebuild();
}

// Colour whole rows: green while overhead, yellow if rising within the hour, dim with no pass,
// blue for the featured satellite.
static void on_draw(lv_event_t *e)
{
    lv_draw_task_t *task = lv_event_get_draw_task(e);
    lv_draw_dsc_base_t *base = task->draw_dsc;
    if (base->part != LV_PART_ITEMS || task->type != LV_DRAW_TASK_TYPE_LABEL) return;
    uint32_t row = base->id1;
    if (row == 0 || row > (uint32_t)s_rows) return;
    static const uint32_t colours[] = {COL_TEXT, COL_GOOD, COL_WARN, COL_DIM, COL_FEAT};
    lv_draw_label_dsc_t *label = task->draw_dsc;
    label->color = lv_color_hex(colours[s_row_style[row - 1]]);
}

static void on_show(void)
{
    s_gen = UINT32_MAX;
    poll(NULL);
    s_timer = lv_timer_create(poll, 1000, NULL);
}

static void on_hide(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
}

void page_sats_build(void)
{
    s_row_sat = heap_caps_calloc(SAT_MAX, sizeof(int), MALLOC_CAP_SPIRAM);
    s_row_style = heap_caps_calloc(SAT_MAX, 1, MALLOC_CAP_SPIRAM);
    lv_obj_t *scr = pages_add("sats", "Satellites", on_show, on_hide);

    lv_obj_t *t = lv_label_create(scr);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_pos(t, 16, 10);
    lv_label_set_text(t, "Satellites");
    lv_obj_t *hint = lv_label_create(scr);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(COL_DIM), 0);
    lv_obj_set_pos(hint, 130, 15);
    lv_label_set_text(hint, "Tap a row: show on map.   Tap " LV_SYMBOL_GPS " column: track it.");
    s_status = lv_label_create(scr);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(s_status, "");
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -16, 15);

    s_table = lv_table_create(scr);
    lv_obj_set_pos(s_table, 10, 42);
    lv_obj_set_size(s_table, DISPLAY_W - 20, DISPLAY_H - 42 - 24);
    lv_table_set_column_count(s_table, NCOLS);
    lv_table_set_column_width(s_table, C_MAP, 88);   // "Map" on one line inside the cell padding
    lv_table_set_column_width(s_table, C_NAME, 230);
    lv_table_set_column_width(s_table, C_PASS, DISPLAY_W - 442);   // the rest of the width
    lv_table_set_column_width(s_table, C_TRACK, 96);
    lv_table_set_cell_value(s_table, 0, C_MAP, "Map");
    lv_table_set_cell_value(s_table, 0, C_NAME, "Satellite");
    lv_table_set_cell_value(s_table, 0, C_PASS, "Next pass over 10\xC2\xB0 (local)");
    lv_table_set_cell_value(s_table, 0, C_TRACK, "Track");
    lv_obj_set_style_bg_color(s_table, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_color(s_table, lv_color_hex(0x16213A), LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_table, lv_color_hex(COL_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_text_font(s_table, &lv_font_montserrat_14, LV_PART_ITEMS);
    lv_obj_set_style_border_color(s_table, lv_color_hex(0x2A3A55), LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(s_table, 6, LV_PART_ITEMS);
    lv_obj_set_style_border_width(s_table, 0, 0);
    lv_obj_set_scroll_dir(s_table, LV_DIR_VER);
    lv_obj_add_event_cb(s_table, on_click, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_table, on_draw, LV_EVENT_DRAW_TASK_ADDED, NULL);
    lv_obj_add_flag(s_table, LV_OBJ_FLAG_SEND_DRAW_TASK_EVENTS);
}
