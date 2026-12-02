// WSJT-X: what it's doing (mode, frequency, Rx/Tx), the stations it has decoded in the last 15
// minutes on a map and in a list, and the QSOs logged this session.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "display.h"
#include "esp_heap_caps.h"
#include "greyline.h"
#include "net.h"
#include "pages.h"
#include "psk.h"
#include "station.h"
#include "ui.h"
#include "wsjtx.h"

#define COL_TEXT 0xF2F5FA
#define COL_DIM  0x8A96A8
#define COL_GOOD 0x5CE06A
#define COL_WARN 0xFFD24A
#define COL_BAD  0xFF5A5A
#define COL_ME   0xFF6EC7   // calling the station

#define HEARD_AGE_S (15 * 60)

// The clock page's map at two-thirds size, top right; heard list on the left; logged below the map.
#define MAP_SW   (MAP_W * 2 / 3)
#define MAP_SH   (MAP_SW / 2)
#define MAP_X    (DISPLAY_W - 16 - MAP_SW)
#define MAP_Y    UI_SY(44)
#define LIST_X   16
#define LIST_W   (MAP_X - 12 - LIST_X)
#define LIST_Y   (MAP_Y + 22)
#define ROW_H    20
#define ROWS     ((DISPLAY_H - 52 - LIST_Y) / ROW_H)   // above the legend
#define MAX_ROWS 24
#define LOG_Y    (MAP_Y + MAP_SH + 10)
#define LOG_ROWS ((DISPLAY_H - 30 - LOG_Y - 22) / ROW_H)
#define MAX_LOG_ROWS 8
#define MAX_DOTS 60
#define MAX_TAGS 10

static lv_obj_t *s_scr, *s_dyn;   // s_dyn: the rows, dots and tags, only while the page is shown
static lv_obj_t *s_state, *s_map, *s_de, *s_dot[MAX_DOTS], *s_tag[MAX_TAGS];
static lv_obj_t *s_call[MAX_ROWS], *s_snr[MAX_ROWS], *s_where[MAX_ROWS], *s_empty;
static lv_obj_t *s_log[MAX_LOG_ROWS], *s_log_empty;
static lv_timer_t *s_timer;
static uint32_t s_seen_gen = UINT32_MAX;
static time_t s_drawn_at;
static wsjtx_station_t *s_heard, *s_logged;   // PSRAM scratch for the lists

static lv_obj_t *label(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, const char *t)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, t);
    return l;
}

static void map_pos(double lat, double lon, int *x, int *y)
{
    int mx, my;
    greyline_project(lat, lon, &mx, &my);
    *x = MAP_X + mx * MAP_SW / MAP_W;
    *y = MAP_Y + my * MAP_SH / MAP_H;
}

static void fmt_age(char *out, size_t n, time_t at, time_t now)
{
    long s = (long)(now - at);
    if (s < 60) snprintf(out, n, "%lds", s < 0 ? 0 : s);
    else snprintf(out, n, "%ldm", s / 60);
}

static void update_state(void)
{
    wsjtx_status_t st;
    wsjtx_status(&st);
    if (!st.alive) {
        if (net_state() == NET_CONNECTED) {
            lv_label_set_text_fmt(s_state, "%s  In WSJT-X: Settings > Reporting > UDP Server %s (or %s), port %d",
                                  st.last ? "WSJT-X stopped." : "Not heard yet.", net_ip(), WSJTX_MCAST, WSJTX_PORT);
        } else {
            lv_label_set_text(s_state, "Waiting for Wi-Fi");
        }
        lv_obj_set_style_text_color(s_state, lv_color_hex(COL_DIM), 0);
        return;
    }
    const char *what = st.transmitting ? "Transmitting" : st.decoding ? "Decoding" : st.tx_enabled ? "Tx enabled" : "Receiving";
    char dx[32] = "";
    if (st.dx_call[0]) snprintf(dx, sizeof(dx), "   working %s", st.dx_call);
    ui_label_printf(s_state, "%s   %.3f MHz   %s%s", st.mode[0] ? st.mode : "?", st.dial_hz / 1e6, what, dx);
    lv_obj_set_style_text_color(s_state, lv_color_hex(st.transmitting ? COL_BAD : COL_GOOD), 0);
}

static void update(lv_timer_t *t)
{
    update_state();
    if (!s_dyn) return;
    time_t now = time(NULL);
    if (wsjtx_generation() == s_seen_gen && now - s_drawn_at < 15) return;
    s_seen_gen = wsjtx_generation();
    s_drawn_at = now;

    int n = wsjtx_heard(s_heard, MAX_DOTS, HEARD_AGE_S);
    int rows = ROWS < MAX_ROWS ? ROWS : MAX_ROWS;
    char buf[48];
    for (int i = 0; i < MAX_ROWS; i++) {
        if (!s_call[i]) continue;
        if (i >= n || i >= rows) {
            lv_obj_add_flag(s_call[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_snr[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_where[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const wsjtx_station_t *s = &s_heard[i];
        uint32_t c = s->to_me ? COL_ME : s->logged ? COL_DIM : s->cq ? COL_GOOD : COL_TEXT;
        lv_label_set_text_fmt(s_call[i], "%s%s", s->call, s->logged ? " " LV_SYMBOL_OK : "");
        lv_obj_set_style_text_color(s_call[i], lv_color_hex(c), 0);
        lv_label_set_text_fmt(s_snr[i], "%+d", s->snr);
        char age[8];
        fmt_age(age, sizeof(age), s->at, now);
        snprintf(buf, sizeof(buf), "%s  %s  %s", s->grid[0] ? s->grid : "    ", psk_band_names[s->band], age);
        lv_label_set_text(s_where[i], buf);
        lv_obj_set_style_text_color(s_where[i], lv_color_hex(psk_band_colours[s->band]), 0);
        lv_obj_remove_flag(s_call[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_snr[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_where[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (n) lv_obj_add_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_empty, LV_OBJ_FLAG_HIDDEN);

    // Map: a dot per station heard (band colour; white ring = logged, pink = calling you), and
    // call labels for the newest few.
    int tags = 0;
    for (int i = 0; i < MAX_DOTS; i++) {
        lv_obj_t *d = s_dot[i];
        if (i >= n || !s_heard[i].have_pos) {
            lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const wsjtx_station_t *s = &s_heard[i];
        int x, y, size = s->logged || s->to_me ? 12 : 9;
        map_pos(s->lat, s->lon, &x, &y);
        lv_obj_set_size(d, size, size);
        lv_obj_set_pos(d, x - size / 2, y - size / 2);
        lv_obj_set_style_bg_color(d, lv_color_hex(psk_band_colours[s->band]), 0);
        lv_obj_set_style_bg_opa(d, s->from_grid ? LV_OPA_COVER : LV_OPA_60, 0);   // faded: placed by prefix
        lv_obj_set_style_border_width(d, s->logged || s->to_me ? 2 : 1, 0);
        lv_obj_set_style_border_color(d, lv_color_hex(s->to_me ? COL_ME : s->logged ? 0xFFFFFF : 0x000000), 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
        if (tags < MAX_TAGS) {
            lv_obj_t *tg = s_tag[tags++];
            lv_label_set_text(tg, s->call);
            lv_obj_set_style_text_color(tg, lv_color_hex(s->to_me ? COL_ME : COL_TEXT), 0);
            lv_obj_set_pos(tg, x > MAP_X + MAP_SW - 80 ? x - 76 : x + 7, y - 8);
            lv_obj_remove_flag(tg, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (int i = tags; i < MAX_TAGS; i++) lv_obj_add_flag(s_tag[i], LV_OBJ_FLAG_HIDDEN);

    double lat, lon;
    if (station_latlon(&lat, &lon)) {
        int x, y;
        map_pos(lat, lon, &x, &y);
        lv_obj_set_pos(s_de, x - 6, y - 6);
        lv_obj_remove_flag(s_de, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_invalidate(s_map);

    // Logged this session
    int ln = wsjtx_logged(s_logged, MAX_LOG_ROWS);
    int lrows = LOG_ROWS < MAX_LOG_ROWS ? LOG_ROWS : MAX_LOG_ROWS;
    for (int i = 0; i < MAX_LOG_ROWS; i++) {
        if (!s_log[i]) continue;
        if (i >= ln || i >= lrows) {
            lv_obj_add_flag(s_log[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const wsjtx_station_t *q = &s_logged[i];
        struct tm tm;
        gmtime_r(&q->at, &tm);
        lv_label_set_text_fmt(s_log[i], "%02d:%02dz   %-10s  %-4s  %s  %s", tm.tm_hour, tm.tm_min, q->call,
                              q->grid[0] ? q->grid : "", psk_band_names[q->band], q->mode);
        lv_obj_set_style_text_color(s_log[i], lv_color_hex(psk_band_colours[q->band]), 0);
        lv_obj_remove_flag(s_log[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (ln) lv_obj_add_flag(s_log_empty, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_log_empty, LV_OBJ_FLAG_HIDDEN);
}

// The list rows, map dots and tags are made when the page is shown and deleted when it's left,
// so they only take internal RAM while they're on screen.
static void build_dyn(void)
{
    s_dyn = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_dyn);
    lv_obj_set_size(s_dyn, DISPLAY_W, DISPLAY_H);
    lv_obj_remove_flag(s_dyn, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    int call_w = LIST_W * 46 / 100, snr_w = 40;
    int rows = ROWS < MAX_ROWS ? ROWS : MAX_ROWS;
    for (int i = 0; i < MAX_ROWS; i++) s_call[i] = s_snr[i] = s_where[i] = NULL;
    for (int i = 0; i < rows; i++) {
        int y = LIST_Y + i * ROW_H;
        s_call[i] = label(s_dyn, &lv_font_montserrat_14, COL_TEXT, LIST_X, y, "");
        lv_obj_set_width(s_call[i], call_w);
        lv_label_set_long_mode(s_call[i], LV_LABEL_LONG_CLIP);
        s_snr[i] = label(s_dyn, &lv_font_montserrat_14, COL_DIM, LIST_X + call_w, y, "");
        s_where[i] = label(s_dyn, &lv_font_montserrat_14, COL_DIM, LIST_X + call_w + snr_w, y, "");
        lv_obj_set_width(s_where[i], LIST_W - call_w - snr_w);
        lv_label_set_long_mode(s_where[i], LV_LABEL_LONG_CLIP);
    }
    for (int i = 0; i < MAX_DOTS; i++) {
        lv_obj_t *d = s_dot[i] = lv_obj_create(s_dyn);
        lv_obj_remove_style_all(d);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < MAX_TAGS; i++) {
        s_tag[i] = label(s_dyn, &lv_font_montserrat_14, COL_TEXT, 0, 0, "");
        lv_obj_set_style_bg_color(s_tag[i], lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_tag[i], LV_OPA_60, 0);
        lv_obj_set_style_pad_hor(s_tag[i], 2, 0);
        lv_obj_add_flag(s_tag[i], LV_OBJ_FLAG_HIDDEN);
    }
    int lrows = LOG_ROWS < MAX_LOG_ROWS ? LOG_ROWS : MAX_LOG_ROWS;
    for (int i = 0; i < MAX_LOG_ROWS; i++) s_log[i] = NULL;
    for (int i = 0; i < lrows; i++) {
        s_log[i] = label(s_dyn, &lv_font_montserrat_14, COL_TEXT, MAP_X, LOG_Y + 22 + i * ROW_H, "");
    }
}

static void on_show(void)
{
    if (!s_dyn) build_dyn();
    s_seen_gen = UINT32_MAX;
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

lv_obj_t *page_wsjtx_screen(void) { return s_scr; }

void page_wsjtx_build(void)
{
    s_heard = heap_caps_malloc(MAX_DOTS * sizeof(wsjtx_station_t), MALLOC_CAP_SPIRAM);
    s_logged = heap_caps_malloc(MAX_LOG_ROWS * sizeof(wsjtx_station_t), MALLOC_CAP_SPIRAM);
    lv_obj_t *scr = s_scr = pages_add("wsjtx", "WSJT-X", on_show, on_hide);
    if (!scr || !s_heard || !s_logged) return;
    label(scr, &lv_font_montserrat_20, COL_TEXT, 16, 10, "WSJT-X");
    s_state = label(scr, &lv_font_montserrat_14, COL_DIM, 110, 15, "");
    lv_obj_set_width(s_state, DISPLAY_W - 110 - 16);
    lv_label_set_long_mode(s_state, LV_LABEL_LONG_SCROLL_CIRCULAR);

    label(scr, &lv_font_montserrat_14, COL_DIM, LIST_X, MAP_Y, "Heard, last 15 min");
    s_empty = label(scr, &lv_font_montserrat_14, COL_DIM, LIST_X, LIST_Y, "Nothing decoded yet");
    label(scr, &lv_font_montserrat_14, COL_DIM, LIST_X, DISPLAY_H - 48, "Green: CQ   Pink: calling you");

    s_map = lv_image_create(scr);
    lv_image_set_src(s_map, ui_map_image());
    lv_obj_set_size(s_map, MAP_SW, MAP_SH);
    lv_image_set_inner_align(s_map, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_pos(s_map, MAP_X, MAP_Y);
    s_de = lv_obj_create(scr);
    lv_obj_remove_style_all(s_de);
    lv_obj_set_size(s_de, 12, 12);
    lv_obj_set_style_radius(s_de, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_de, lv_color_hex(0xFF3B3B), 0);
    lv_obj_set_style_bg_opa(s_de, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_de, 2, 0);
    lv_obj_set_style_border_color(s_de, lv_color_hex(0xFFFFFF), 0);
    lv_obj_remove_flag(s_de, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_de, LV_OBJ_FLAG_HIDDEN);

    label(scr, &lv_font_montserrat_14, COL_DIM, MAP_X, LOG_Y, "Logged since start-up");
    s_log_empty = label(scr, &lv_font_montserrat_14, COL_DIM, MAP_X, LOG_Y + 22, "No QSOs logged yet");
}
