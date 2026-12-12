// Page: US amateur band plan.
//
// One bar per HF/6 m band, split into CW/data and phone segments, with markers for the frequencies
// people look for. Buttons on the right dim everything outside a licence class's privileges
// (FCC 97.301). Tap a band for the common per-mode frequencies on it. Segments and privileges are
// FCC rules; the markers and per-mode frequencies are common conventions, not rules.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "display.h"
#include "nvs.h"
#include "pages.h"
#include "psk.h"

#define COL_TEXT  0xF2F5FA
#define COL_DIM   0x8A96A8
#define COL_CW    0x3A6EA5   // CW / data
#define COL_PHONE 0xC97B2E   // phone (and image)

typedef struct { float lo, hi; uint32_t colour; } seg_t;
typedef struct { float khz; const char *label; } mark_t;
// Mode classes for privileges. 0 means "any mode" (General's ranges: the band's own CW/phone
// segments already say what goes where).
enum { M_CW = 1, M_DATA = 2, M_PHONE = 4, M_ANY = 0 };
typedef struct { float lo, hi; uint8_t modes; } range_t;
typedef struct { const char *mode, *freq; } use_t;

enum { LIC_ALL, LIC_EXTRA, LIC_GENERAL, LIC_TECH, LIC_COUNT };

typedef struct {
    const char *name;
    float lo, hi;              // kHz
    uint8_t band;              // PSK_BAND_* for the colour swatch
    seg_t seg[3];
    mark_t mark[4];
    range_t general[3], tech[3];   // privileges; {0,0} ends the list. Extra has the whole band.
    use_t use[16];             // popup: common frequencies by mode (kHz)
} band_t;

static const band_t s_bands[] = {
    {"160m", 1800, 2000, PSK_BAND_160, {{1800, 1843, COL_CW}, {1843, 2000, COL_PHONE}}, {{1840, "FT8"}, {1910, "SSB"}},
     {{1800, 2000}}, {{0, 0}},
     {{"CW", "1800-1843"}, {"CW QRP", "1810"}, {"WSPR", "1836.6"}, {"FT8", "1840"}, {"SSB", "1843-2000"}, {"AM", "1885"}}},
    {"80m", 3500, 4000, PSK_BAND_80, {{3500, 3600, COL_CW}, {3600, 4000, COL_PHONE}}, {{3573, "FT8"}, {3985, "SSB"}},
     {{3525, 3600}, {3800, 4000}}, {{3525, 3600, M_CW}},
     {{"CW", "3500-3600"}, {"CW QRP", "3560"}, {"WSPR", "3568.6"}, {"RTTY / data", "3570-3600"}, {"FT8", "3573"},
      {"FT4", "3575"}, {"JS8", "3578"}, {"SSB (US)", "3600-4000"}, {"DX window", "3790-3800"}, {"SSTV", "3845"},
      {"AM", "3885"}, {"SSB QRP", "3985"}}},
    {"40m", 7000, 7300, PSK_BAND_40, {{7000, 7125, COL_CW}, {7125, 7300, COL_PHONE}}, {{7074, "FT8"}, {7030, "QRP"}, {7200, "SSB"}},
     {{7025, 7125}, {7175, 7300}}, {{7025, 7125, M_CW}},
     {{"CW", "7000-7125"}, {"CW QRP", "7030"}, {"WSPR", "7038.6"}, {"FT4", "7047.5"}, {"PSK31", "7070"}, {"FT8", "7074"},
      {"JS8", "7078"}, {"RTTY / data", "7080-7125"}, {"SSB (US)", "7125-7300"}, {"SSTV", "7171"}, {"SSB QRP", "7285"},
      {"AM", "7290"}}},
    {"30m", 10100, 10150, PSK_BAND_30, {{10100, 10150, COL_CW}}, {{10136, "FT8"}, {10140, "FT4"}, {10106, "QRP"}},
     {{10100, 10150}}, {{0, 0}},
     {{"CW", "10100-10130"}, {"CW QRP", "10106"}, {"JS8", "10130"}, {"FT8", "10136"}, {"WSPR", "10138.7"},
      {"FT4", "10140"}, {"PSK31", "10142"}, {"Limits", "CW & data, 200 W"}}},
    {"20m", 14000, 14350, PSK_BAND_20, {{14000, 14150, COL_CW}, {14150, 14350, COL_PHONE}}, {{14074, "FT8/4"}, {14100, "NCDXF"}, {14300, "MM"}},
     {{14025, 14150}, {14225, 14350}}, {{0, 0}},
     {{"CW", "14000-14150"}, {"CW QRP", "14060"}, {"PSK31", "14070"}, {"FT8", "14074"}, {"JS8", "14078"}, {"FT4", "14080"},
      {"RTTY", "14080-14099"}, {"WSPR", "14095.6"}, {"NCDXF beacons", "14100"}, {"SSB (US)", "14150-14350"},
      {"SSTV", "14230"}, {"SSB QRP", "14285"}, {"AM", "14286"}, {"Maritime net", "14300"}}},
    {"17m", 18068, 18168, PSK_BAND_17, {{18068, 18110, COL_CW}, {18110, 18168, COL_PHONE}}, {{18100, "FT8"}, {18110, "NCDXF"}},
     {{18068, 18168}}, {{0, 0}},
     {{"CW", "18068-18110"}, {"CW QRP", "18086"}, {"FT8", "18100"}, {"FT4", "18104"}, {"WSPR", "18104.6"},
      {"NCDXF beacons", "18110"}, {"SSB", "18110-18168"}}},
    {"15m", 21000, 21450, PSK_BAND_15, {{21000, 21200, COL_CW}, {21200, 21450, COL_PHONE}}, {{21074, "FT8"}, {21150, "NCDXF"}, {21300, "SSB"}},
     {{21025, 21200}, {21275, 21450}}, {{21025, 21200, M_CW}},
     {{"CW", "21000-21200"}, {"CW QRP", "21060"}, {"PSK31", "21070"}, {"FT8", "21074"}, {"JS8", "21078"},
      {"RTTY", "21080-21100"}, {"WSPR", "21094.6"}, {"FT4", "21140"}, {"NCDXF beacons", "21150"},
      {"SSB (US)", "21200-21450"}, {"SSTV", "21340"}, {"SSB QRP", "21385"}}},
    {"12m", 24890, 24990, PSK_BAND_12, {{24890, 24930, COL_CW}, {24930, 24990, COL_PHONE}}, {{24915, "FT8"}, {24930, "NCDXF"}},
     {{24890, 24990}}, {{0, 0}},
     {{"CW", "24890-24930"}, {"CW QRP", "24906"}, {"FT8", "24915"}, {"FT4", "24919"}, {"WSPR", "24924.6"},
      {"NCDXF beacons", "24930"}, {"SSB", "24930-24990"}}},
    {"10m", 28000, 29700, PSK_BAND_10, {{28000, 28300, COL_CW}, {28300, 29700, COL_PHONE}}, {{28074, "FT8"}, {28200, "NCDXF"}, {28400, "SSB"}, {29600, "FM"}},
     {{28000, 29700}}, {{28000, 28300, M_CW | M_DATA}, {28300, 28500, M_CW | M_PHONE}},
     {{"CW", "28000-28300"}, {"CW QRP", "28060"}, {"FT8", "28074"}, {"JS8", "28078"}, {"RTTY", "28080-28150"},
      {"WSPR", "28124.6"}, {"FT4", "28180"}, {"NCDXF beacons", "28200"}, {"Beacons", "28200-28300"},
      {"SSB", "28300-29300"}, {"SSB QRP", "28385"}, {"SSTV", "28680"}, {"AM", "29000-29200"},
      {"Satellites", "29300-29510"}, {"FM repeaters", "29520-29680"}, {"FM simplex call", "29600"}}},
    {"6m", 50000, 54000, PSK_BAND_6, {{50000, 50100, COL_CW}, {50100, 54000, COL_PHONE}}, {{50313, "FT8"}, {52525, "FM"}},
     {{50000, 54000}}, {{50000, 54000}},
     {{"CW / beacons", "50000-50100"}, {"SSB DX window", "50100-50125"}, {"SSB call", "50125"}, {"MSK144", "50260"},
      {"WSPR", "50293"}, {"FT8", "50313"}, {"FT4", "50318"}, {"AM", "50400"}, {"FM simplex call", "52525"},
      {"FM repeaters", "53000-54000"}}},
};
#define NBANDS (int)(sizeof(s_bands) / sizeof(s_bands[0]))

// 60 m is channelised, so it gets a text line (still tappable) rather than a bar.
static const band_t s_60m = {
    "60m", 5330, 5404, PSK_BAND_60, {{0}}, {{0}}, {{5330, 5404}}, {{0, 0}},
    {{"Channel 1", "5330.5"}, {"Channel 2", "5346.5"}, {"Channel 3", "5357.0"}, {"Channel 4", "5371.5"},
     {"Channel 5", "5403.5"}, {"FT8", "5357"}, {"Modes", "USB, CW, data"}, {"Power", "100 W ERP"},
     {"Licence", "General and Extra"}}};

#define BAR_X 184   // clear of the widest range label ("10.100-10.150" ends ~172)
#define BAR_W (UI_SX(670) - BAR_X)
#define ROW_H UI_SY(33)
#define TOP   UI_SY(58)
#define BTN_X UI_SX(684)

static lv_obj_t *s_scr, *s_dim[NBANDS][4], *s_lic_btn[LIC_COUNT], *s_popup;
static int s_lic = LIC_ALL;

static lv_obj_t *rect(lv_obj_t *p, int x, int y, int w, int h, uint32_t c)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w < 1 ? 1 : w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, const char *s)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_obj_set_pos(l, x, y);
    lv_label_set_text(l, s);
    return l;
}

static int khz_to_x(const band_t *b, float khz)
{
    return BAR_X + (int)((khz - b->lo) / (b->hi - b->lo) * BAR_W);
}

// Dims the parts of each bar outside the chosen class's privileges. Up to 4 shaded spans per band
// (the gaps around at most 3 allowed ranges), reused rather than recreated.
static void apply_licence(void)
{
    for (int i = 0; i < NBANDS; i++) {
        const band_t *b = &s_bands[i];
        const range_t *allowed = s_lic == LIC_GENERAL ? b->general : s_lic == LIC_TECH ? b->tech : NULL;
        for (int k = 0; k < 4; k++) lv_obj_add_flag(s_dim[i][k], LV_OBJ_FLAG_HIDDEN);
        if (!allowed) continue;   // All / Extra: nothing dimmed
        float pos = b->lo;
        int k = 0;
        for (int r = 0; r <= 3 && k < 4; r++) {
            float next = (r < 3 && allowed[r].hi > 0) ? allowed[r].lo : b->hi;
            if (next > pos) {
                int x0 = khz_to_x(b, pos), x1 = khz_to_x(b, next);
                lv_obj_set_pos(s_dim[i][k], x0, TOP + i * ROW_H);
                lv_obj_set_size(s_dim[i][k], x1 - x0 < 1 ? 1 : x1 - x0, 16);
                lv_obj_remove_flag(s_dim[i][k], LV_OBJ_FLAG_HIDDEN);
                k++;
            }
            if (r == 3 || allowed[r].hi <= 0) break;
            pos = allowed[r].hi;
        }
    }
    for (int i = 0; i < LIC_COUNT; i++) {
        if (i == s_lic) lv_obj_add_state(s_lic_btn[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_lic_btn[i], LV_STATE_CHECKED);
    }
}

static void on_lic(lv_event_t *e)
{
    s_lic = (int)(intptr_t)lv_event_get_user_data(e);
    apply_licence();
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "lic", (uint8_t)s_lic);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void close_popup(lv_event_t *e)
{
    if (s_popup) {
        lv_obj_delete_async(s_popup);
        s_popup = NULL;
    }
}

// What kind of operating an entry in the popup is, for checking it against privileges.
// Beacons, satellites and the like are listening frequencies: open to everyone.
enum { K_CW, K_DATA, K_PHONE, K_ANY, K_LISTEN };
static int classify(const char *mode)
{
    if (!strncmp(mode, "CW", 2)) return K_CW;   // before the beacon check: "CW / beacons" is CW
    if (strstr(mode, "beacon") || strstr(mode, "Beacon") || strstr(mode, "Satellite")) return K_LISTEN;
    if (strstr(mode, "SSB") || strstr(mode, "AM") || strstr(mode, "FM") || strstr(mode, "SSTV") ||
        strstr(mode, "net") || strstr(mode, "DX window")) return K_PHONE;
    if (!strncmp(mode, "Channel", 7)) return K_ANY;
    if (strstr(mode, "FT") || strstr(mode, "JS8") || strstr(mode, "WSPR") || strstr(mode, "PSK") ||
        strstr(mode, "RTTY") || strstr(mode, "MSK") || strstr(mode, "data")) return K_DATA;
    return -1;   // a note, not a frequency
}

// "14000-14150" or "14074" -> kHz range. False if the text isn't a frequency.
static bool parse_khz(const char *s, float *lo, float *hi)
{
    char *end;
    *lo = strtof(s, &end);
    if (end == s || *lo < 1000) return false;
    *hi = *end == '-' ? strtof(end + 1, NULL) : *lo;
    return *hi >= *lo;
}

// Clips [lo, hi] to the part this class may use for the given kind of operating.
// Returns the allowed width (0 = none), with the clipped range in *alo/*ahi.
static float allowed_part(const band_t *b, int kind, float lo, float hi, float *alo, float *ahi)
{
    const range_t *ranges = s_lic == LIC_GENERAL ? b->general : b->tech;
    static const uint8_t need[] = {M_CW, M_DATA, M_PHONE, 0};
    float best = 0;
    for (int r = 0; r < 3 && ranges[r].hi > 0; r++) {
        if (ranges[r].modes && kind < K_ANY && !(ranges[r].modes & need[kind])) continue;
        float a = lo > ranges[r].lo ? lo : ranges[r].lo, z = hi < ranges[r].hi ? hi : ranges[r].hi;
        bool point = lo == hi && lo >= ranges[r].lo && lo <= ranges[r].hi;
        if (point || z > a) {
            float w = point ? 1 : z - a;
            if (w > best) {
                best = w;
                *alo = point ? lo : a;
                *ahi = point ? hi : z;
            }
        }
    }
    return best;
}

static void fmt_khz(char *buf, size_t n, float lo, float hi)
{
    if (lo == hi) snprintf(buf, n, "%g", lo);
    else snprintf(buf, n, "%g-%g", lo, hi);
}

// Popup with the common frequencies for each mode on one band, checked against the selected
// licence class. Tap anywhere to close.
static void show_band(const band_t *b)
{
    if (s_popup) return;
    s_popup = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_popup);
    lv_obj_set_size(s_popup, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(s_popup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_popup, LV_OPA_60, 0);
    lv_obj_add_flag(s_popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_popup, close_popup, LV_EVENT_CLICKED, NULL);

    int n = 0;
    while (n < 16 && b->use[n].mode) n++;
    int rows = n > 8 ? (n + 1) / 2 : n;
    lv_obj_t *p = lv_obj_create(s_popup);
    lv_obj_set_size(p, n > 8 ? 660 : 360, 84 + rows * 28);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x16213A), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(psk_band_colours[b->band]), 0);
    lv_obj_set_style_border_width(p, 2, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);   // taps fall through and close it

    char title[48];
    if (b->hi >= 10000) snprintf(title, sizeof(title), "%s   %.3f - %.3f MHz", b->name, b->lo / 1000, b->hi / 1000);
    else snprintf(title, sizeof(title), "%s   %.1f - %.1f MHz", b->name, b->lo / 1000, b->hi / 1000);
    text(p, &lv_font_montserrat_20, COL_TEXT, 16, 12, title);
    static const char *lic_names[LIC_COUNT] = {"", "Extra", "General", "Tech"};
    bool filter = s_lic == LIC_GENERAL || s_lic == LIC_TECH;
    char sub[48];
    snprintf(sub, sizeof(sub), filter ? "kHz, %s privileges" : "kHz - tap to close", lic_names[s_lic]);
    if (s_lic == LIC_EXTRA) snprintf(sub, sizeof(sub), "kHz, Extra: all of it");
    text(p, &lv_font_montserrat_14, COL_DIM, 16, 40, sub);   // own line: the title can be wide
    for (int i = 0; i < n; i++) {
        int col = n > 8 && i >= rows, row = col ? i - rows : i;
        int x = 16 + col * 330, y = 66 + row * 28;
        text(p, &lv_font_montserrat_14, COL_DIM, x, y, b->use[i].mode);

        // Normal: white. Partly yours: yellow, showing your part. Not yours: dimmed with a cross.
        char freq[40];
        strlcpy(freq, b->use[i].freq, sizeof(freq));
        uint32_t colour = COL_TEXT;
        float lo, hi, alo = 0, ahi = 0;
        int kind = classify(b->use[i].mode);
        if (filter && kind == K_LISTEN) {
            snprintf(freq, sizeof(freq), "%s  listen", b->use[i].freq);
        } else if (filter && kind >= 0 && parse_khz(b->use[i].freq, &lo, &hi)) {
            float w = allowed_part(b, kind, lo, hi, &alo, &ahi);
            if (w <= 0) {
                snprintf(freq, sizeof(freq), "%s  " LV_SYMBOL_CLOSE, b->use[i].freq);
                colour = 0x55607A;
            } else if (alo > lo || ahi < hi) {
                fmt_khz(freq, sizeof(freq), alo, ahi);
                colour = 0xFFD24A;
            }
        }
        text(p, &lv_font_montserrat_20, colour, x + 140, y - 3, freq);
    }
}

static void close_popup_on_hide(void)
{
    close_popup(NULL);
}

static void on_band_tap(lv_event_t *e)
{
    show_band((const band_t *)lv_event_get_user_data(e));
}

// Transparent tap target over a row.
static void tap_area(int x, int y, int w, int h, const band_t *b)
{
    lv_obj_t *o = lv_obj_create(s_scr);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(0xFFFFFF), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_add_event_cb(o, on_band_tap, LV_EVENT_CLICKED, (void *)b);
}

void page_bandplan_build(void)
{
    lv_obj_t *scr = s_scr = pages_add("bandplan", "Band plan", NULL, close_popup_on_hide);
    text(scr, &lv_font_montserrat_20, COL_TEXT, 16, 12, "US band plan");
    rect(scr, 220, 18, 14, 10, COL_CW);
    text(scr, &lv_font_montserrat_14, COL_DIM, 238, 14, "CW / data");
    rect(scr, 330, 18, 14, 10, COL_PHONE);
    text(scr, &lv_font_montserrat_14, COL_DIM, 348, 14, "Phone");
    text(scr, &lv_font_montserrat_14, COL_DIM, 420, 14, "Tap a band for frequencies by mode");

    for (int i = 0; i < NBANDS; i++) {
        const band_t *b = &s_bands[i];
        int y = TOP + i * ROW_H;
        rect(scr, 16, y + 5, 8, 8, psk_band_colours[b->band]);
        text(scr, &lv_font_montserrat_14, COL_TEXT, 30, y, b->name);
        char range[24];
        if (b->hi >= 10000) snprintf(range, sizeof(range), "%.3f-%.3f", b->lo / 1000, b->hi / 1000);
        else snprintf(range, sizeof(range), "%.1f-%.1f", b->lo / 1000, b->hi / 1000);
        text(scr, &lv_font_montserrat_14, COL_DIM, 72, y, range);

        for (int s = 0; s < 3 && b->seg[s].hi > 0; s++) {
            int x0 = khz_to_x(b, b->seg[s].lo), x1 = khz_to_x(b, b->seg[s].hi);
            rect(scr, x0, y + 2, x1 - x0, 12, b->seg[s].colour);
        }
        // Licence shading sits over the bar but under the markers.
        for (int k = 0; k < 4; k++) {
            s_dim[i][k] = rect(scr, 0, y, 1, 16, 0x0B1220);
            lv_obj_set_style_bg_opa(s_dim[i][k], LV_OPA_80, 0);
            lv_obj_add_flag(s_dim[i][k], LV_OBJ_FLAG_HIDDEN);
        }
        for (int m = 0; m < 4 && b->mark[m].label; m++) {
            int x = khz_to_x(b, b->mark[m].khz);
            rect(scr, x, y, 2, 16, 0xFFFFFF);
            text(scr, &lv_font_montserrat_14, COL_TEXT, x - 14, y + 15, b->mark[m].label);
        }
        tap_area(10, y - 2, BTN_X - 16, ROW_H, b);
    }

    int y = TOP + NBANDS * ROW_H + 4;
    text(scr, &lv_font_montserrat_14, COL_TEXT, 16, y,
         "60m (USB, 100 W ERP): 5330.5  5346.5  5357.0  5371.5  5403.5 kHz");
    tap_area(10, y - 2, BTN_X - 16, 20, &s_60m);
    text(scr, &lv_font_montserrat_14, COL_TEXT, 16, y + 20,
         "2m: 144.174 FT8  144.200 SSB call  146.520 FM call     70cm: 432.100 SSB call  446.000 FM call");

    // Licence class buttons down the right-hand side.
    static const char *names[LIC_COUNT] = {"All", "Extra", "General", "Tech"};
    text(scr, &lv_font_montserrat_14, COL_DIM, BTN_X, TOP - 4, "Privileges");
    for (int i = 0; i < LIC_COUNT; i++) {
        lv_obj_t *btn = s_lic_btn[i] = lv_button_create(scr);
        lv_obj_set_size(btn, 100, 44);
        lv_obj_set_pos(btn, BTN_X, TOP + 18 + i * 54);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x223047), 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x2E7DBA), LV_STATE_CHECKED);
        lv_obj_set_style_shadow_width(btn, 0, 0);
        lv_obj_t *t = lv_label_create(btn);
        lv_label_set_text(t, names[i]);
        lv_obj_center(t);
        lv_obj_add_event_cb(btn, on_lic, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }

    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "lic", &v) == ESP_OK && v < LIC_COUNT) s_lic = v;
        nvs_close(h);
    }
    apply_licence();
}
