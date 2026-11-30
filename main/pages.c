#include "pages.h"

#include "display.h"

#define MAX_PAGES 10

typedef struct {
    lv_obj_t *scr;
    page_cb_t on_show, on_hide;
} page_t;

static page_t s_pages[MAX_PAGES];
static int s_count, s_current;

static void go_to(int idx, bool forward)
{
    if (idx < 0 || idx >= s_count || idx == s_current) return;
    if (s_pages[s_current].on_hide) s_pages[s_current].on_hide();
    s_current = idx;
    if (s_pages[idx].on_show) s_pages[idx].on_show();
    lv_screen_load_anim(s_pages[idx].scr, forward ? LV_SCR_LOAD_ANIM_MOVE_LEFT : LV_SCR_LOAD_ANIM_MOVE_RIGHT,
                        220, 0, false);
}

static void on_gesture(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir == LV_DIR_LEFT) go_to(s_current + 1, true);
    else if (dir == LV_DIR_RIGHT) go_to(s_current - 1, false);
    else return;
    lv_indev_wait_release(indev);   // so the swipe doesn't also count as a tap on what's under it
}

static void hook(lv_obj_t *scr)
{
    lv_obj_add_event_cb(scr, on_gesture, LV_EVENT_GESTURE, NULL);
}

void pages_init(lv_obj_t *clock_screen)
{
    s_pages[0] = (page_t){.scr = clock_screen};
    s_count = 1;
    hook(clock_screen);
}

lv_obj_t *pages_add(page_cb_t on_show, page_cb_t on_hide)
{
    if (s_count >= MAX_PAGES) return NULL;
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    display_frame(scr);
    s_pages[s_count++] = (page_t){.scr = scr, .on_show = on_show, .on_hide = on_hide};
    hook(scr);
    return scr;
}

void pages_finish(void)
{
    const int dot = 8, gap = 8, w = s_count * dot + (s_count - 1) * gap;
    for (int p = 0; p < s_count; p++) {
        // The clock page has the space-weather strip along the bottom, so its dots sit just above it.
        int y = p == 0 ? DISPLAY_H - 30 - dot - 6 : DISPLAY_H - dot - 8;
        for (int i = 0; i < s_count; i++) {
            lv_obj_t *d = lv_obj_create(s_pages[p].scr);
            lv_obj_remove_style_all(d);
            lv_obj_set_size(d, dot, dot);
            lv_obj_set_pos(d, (DISPLAY_W - w) / 2 + i * (dot + gap), y);
            lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_opa(d, i == p ? LV_OPA_COVER : LV_OPA_40, 0);
            lv_obj_set_style_bg_color(d, lv_color_hex(0xF2F5FA), 0);
            lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        }
    }
}

int pages_current(void) { return s_current; }
