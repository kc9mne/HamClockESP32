#include "cty.h"

#include <ctype.h>
#include <string.h>

const char *const cty_cont_names[7] = {"NA", "SA", "EU", "AF", "AS", "OC", "AN"};

static const cty_prefix_t *find(const cty_prefix_t *tab, int n, const char *key)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(key, tab[mid].key);
        if (c == 0) return &tab[mid];
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}

// Rough centre of each US call area, so stateside spots spread out instead of stacking up.
static const float us_area[10][2] = {
    {42.0f, -97.0f},   // 0: CO IA KS MN MO NE ND SD
    {43.0f, -71.5f},   // 1: New England
    {41.5f, -74.5f},   // 2: NY NJ
    {40.0f, -77.0f},   // 3: PA MD DE DC
    {33.5f, -84.0f},   // 4: Southeast
    {32.5f, -97.0f},   // 5: TX OK AR LA MS NM
    {36.5f, -119.5f},  // 6: California
    {42.5f, -114.0f},  // 7: Northwest and mountain states
    {40.5f, -82.5f},   // 8: MI OH WV
    {41.5f, -88.0f},   // 9: IL IN WI
};

static bool fill(const cty_prefix_t *p, cty_result_t *out)
{
    out->entity = &cty_entities[p->entity];
    out->lat = (p->has_ll ? p->lat100 : out->entity->lat100) / 100.0f;
    out->lon = (p->has_ll ? p->lon100 : out->entity->lon100) / 100.0f;
    return true;
}

bool cty_lookup(const char *call_in, cty_result_t *out)
{
    char call[20];
    size_t n = 0;
    for (; call_in[n] && n < sizeof(call) - 1; n++) {
        call[n] = toupper((unsigned char)call_in[n]);
    }
    call[n] = '\0';
    if (!n) return false;

    const cty_prefix_t *p = find(cty_exact, cty_exact_count, call);
    if (p) return fill(p, out);

    // Portable operation: use whichever side of the '/' says where the station is.
    // "DL/W1ABC" -> DL, "W1ABC/P" -> W1ABC, "W1ABC/6" -> area 6.
    char *base = call;
    int area_override = -1;
    char *slash = strchr(call, '/');
    if (slash) {
        *slash = '\0';
        char *a = call, *b = slash + 1;
        if (strlen(b) == 1 && isdigit((unsigned char)b[0])) {
            area_override = b[0] - '0';
            base = a;
        } else if (!strcmp(b, "P") || !strcmp(b, "M") || !strcmp(b, "MM") || !strcmp(b, "AM") ||
                   !strcmp(b, "QRP") || !strcmp(b, "A") || strlen(b) == 0) {
            base = a;
        } else {
            base = strlen(a) <= strlen(b) ? a : b;   // the shorter part is normally the prefix
        }
    }

    for (int len = (int)strlen(base); len > 0; len--) {
        char key[20];
        memcpy(key, base, len);
        key[len] = '\0';
        p = find(cty_prefixes, cty_prefixes_count, key);
        if (!p) continue;
        fill(p, out);
        if (!strcmp(out->entity->name, "United States") && !p->has_ll) {
            int area = area_override;
            for (const char *c = base; area < 0 && *c; c++) {
                if (isdigit((unsigned char)*c)) area = *c - '0';
            }
            if (area >= 0) {
                out->lat = us_area[area][0];
                out->lon = us_area[area][1];
            }
        }
        return true;
    }
    return false;
}
