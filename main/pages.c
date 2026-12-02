#include "pages.h"

#include <string.h>

#include "display.h"
#include "esp_log.h"
#include "nvs.h"

#define MAX_PAGES 14
#define DOT 8
#define DOT_GAP 8

typedef struct {
    lv_obj_t *scr;
    page_cb_t on_show, on_hide;
    const char *key, *name;
    bool on;
    lv_obj_t *dots[MAX_PAGES];   // this page's row of indicator dots, one per page
} page_t;

static page_t s_pages[MAX_PAGES];
static int s_count, s_current, s_home;

// Settings can't be switched off, or there would be no way back to it.
static bool locked(int i) { return !strcmp(s_pages[i].key, "settings"); }

static void go_to(int idx, bool forward)
{
    if (idx < 0 || idx >= s_count || idx == s_current) return;
    if (s_pages[s_current].on_hide) s_pages[s_current].on_hide();
    s_current = idx;
    if (s_pages[idx].on_show) s_pages[idx].on_show();
    lv_screen_load_anim(s_pages[idx].scr, forward ? LV_SCR_LOAD_ANIM_MOVE_LEFT : LV_SCR_LOAD_ANIM_MOVE_RIGHT,
                        220, 0, false);
}

// The next page that's switched on, in direction step (+1/-1), or -1 at the end.
static int next_on(int from, int step)
{
    for (int i = from + step; i >= 0 && i < s_count; i += step) {
        if (s_pages[i].on) return i;
    }
    return -1;
}

static void on_gesture(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir == LV_DIR_LEFT) go_to(next_on(s_current, 1), true);
    else if (dir == LV_DIR_RIGHT) go_to(next_on(s_current, -1), false);
    else return;
    lv_indev_wait_release(indev);   // so the swipe doesn't also count as a tap on what's under it
}

static void hook(lv_obj_t *scr)
{
    lv_obj_add_event_cb(scr, on_gesture, LV_EVENT_GESTURE, NULL);
}

void pages_init(lv_obj_t *clock_screen)
{
    s_pages[0] = (page_t){.scr = clock_screen, .key = "clock", .name = "Clock", .on = true};
    s_count = 1;
    hook(clock_screen);
}

lv_obj_t *pages_add(const char *key, const char *name, page_cb_t on_show, page_cb_t on_hide)
{
    if (s_count >= MAX_PAGES) return NULL;
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    display_frame(scr);
    s_pages[s_count++] = (page_t){.scr = scr, .on_show = on_show, .on_hide = on_hide, .key = key, .name = name, .on = true};
    hook(scr);
    return scr;
}

// Lays out each page's dots for the pages that are switched on.
static void layout_dots(void)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) n += s_pages[i].on;
    const int w = n * DOT + (n - 1) * DOT_GAP;
    for (int p = 0; p < s_count; p++) {
        // The clock page has the space-weather strip along the bottom, so its dots sit just above it.
        int y = p == 0 ? DISPLAY_H - 30 - DOT - 6 : DISPLAY_H - DOT - 8;
        int k = 0;
        for (int i = 0; i < s_count; i++) {
            lv_obj_t *d = s_pages[p].dots[i];
            if (!s_pages[i].on) {
                lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(d, (DISPLAY_W - w) / 2 + k++ * (DOT + DOT_GAP), y);
        }
    }
}

// Saved as page keys, so pages added or reordered by later firmware don't shift the choices.
static void save(void)
{
    char off[160] = "";
    for (int i = 0; i < s_count; i++) {
        if (s_pages[i].on) continue;
        if (off[0]) strlcat(off, ",", sizeof(off));
        strlcat(off, s_pages[i].key, sizeof(off));
    }
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "pg_off", off);
    nvs_set_str(h, "pg_home", s_pages[s_home].key);
    nvs_commit(h);
    nvs_close(h);
}

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READONLY, &h) != ESP_OK) return;
    char off[160], home[24];
    size_t n = sizeof(off);
    if (nvs_get_str(h, "pg_off", off, &n) == ESP_OK) {
        for (char *save, *k = strtok_r(off, ",", &save); k; k = strtok_r(NULL, ",", &save)) {
            for (int i = 0; i < s_count; i++) {
                if (!strcmp(s_pages[i].key, k) && !locked(i)) s_pages[i].on = false;
            }
        }
    }
    n = sizeof(home);
    if (nvs_get_str(h, "pg_home", home, &n) == ESP_OK) {
        for (int i = 0; i < s_count; i++) {
            if (!strcmp(s_pages[i].key, home)) s_home = i;
        }
    }
    nvs_close(h);
    s_pages[s_home].on = true;
}

void pages_finish(void)
{
    for (int p = 0; p < s_count; p++) {
        for (int i = 0; i < s_count; i++) {
            lv_obj_t *d = s_pages[p].dots[i] = lv_obj_create(s_pages[p].scr);
            lv_obj_remove_style_all(d);
            lv_obj_set_size(d, DOT, DOT);
            lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_opa(d, i == p ? LV_OPA_COVER : LV_OPA_40, 0);
            lv_obj_set_style_bg_color(d, lv_color_hex(0xF2F5FA), 0);
            lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        }
    }
    load();
    layout_dots();
    // Start on the chosen page.
    if (s_home != 0) {
        s_current = s_home;
        if (s_pages[s_home].on_show) s_pages[s_home].on_show();
        lv_screen_load(s_pages[s_home].scr);
    }
}

int pages_current(void) { return s_current; }

void pages_show(lv_obj_t *scr)
{
    for (int i = 0; i < s_count; i++) {
        if (s_pages[i].scr == scr) go_to(i, i > s_current);
    }
}

int pages_count(void) { return s_count; }
const char *pages_name(int i) { return s_pages[i].name; }
bool pages_is_on(int i) { return s_pages[i].on; }
bool pages_is_locked(int i) { return locked(i) || i == s_home; }
int pages_home(void) { return s_home; }

void pages_set_on(int i, bool on)
{
    if (i < 0 || i >= s_count || (!on && pages_is_locked(i))) return;
    s_pages[i].on = on;
    layout_dots();
    save();
}

void pages_set_home(int i)
{
    if (i < 0 || i >= s_count) return;
    s_home = i;
    s_pages[i].on = true;
    layout_dots();
    save();
}
