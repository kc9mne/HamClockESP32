#include "sun.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define DEG2RAD(x) ((x) * (M_PI / 180.0))
#define RAD2DEG(x) ((x) * (180.0 / M_PI))

static double wrap360(double x)
{
    x = fmod(x, 360.0);
    return x < 0 ? x + 360.0 : x;
}

static double wrap180(double x)
{
    x = wrap360(x + 180.0) - 180.0;
    return x;
}

void sun_position(time_t t, sun_pos_t *out)
{
    double jd = (double)t / 86400.0 + 2440587.5;
    double T = (jd - 2451545.0) / 36525.0;

    double L0 = wrap360(280.46646 + T * (36000.76983 + T * 0.0003032));
    double M = 357.52911 + T * (35999.05029 - 0.0001537 * T);
    double e = 0.016708634 - T * (0.000042037 + 0.0000001267 * T);
    double Mr = DEG2RAD(M);
    double C = sin(Mr) * (1.914602 - T * (0.004817 + 0.000014 * T)) +
               sin(2 * Mr) * (0.019993 - 0.000101 * T) + sin(3 * Mr) * 0.000289;
    double omega = DEG2RAD(125.04 - 1934.136 * T);
    double app_long = DEG2RAD(L0 + C - 0.00569 - 0.00478 * sin(omega));
    double eps0 = 23.0 + (26.0 + (21.448 - T * (46.815 + T * (0.00059 - T * 0.001813))) / 60.0) / 60.0;
    double eps = DEG2RAD(eps0 + 0.00256 * cos(omega));

    double dec = asin(sin(eps) * sin(app_long));
    double y = tan(eps / 2) * tan(eps / 2);
    double L0r = DEG2RAD(L0);
    double eot = 4.0 * RAD2DEG(y * sin(2 * L0r) - 2 * e * sin(Mr) + 4 * e * y * sin(Mr) * cos(2 * L0r) -
                               0.5 * y * y * sin(4 * L0r) - 1.25 * e * e * sin(2 * Mr));

    double utc_hours = fmod((double)t, 86400.0) / 3600.0;
    out->declination_deg = RAD2DEG(dec);
    out->eot_min = eot;
    out->subsolar_lon_deg = wrap180(-15.0 * (utc_hours - 12.0 + eot / 60.0));
}

bool sun_rise_set(time_t t, double lat_deg, double lon_deg, time_t *rise, time_t *set)
{
    time_t day0 = t - (t % 86400);
    // Solar noon at this longitude, then refine the position once at that time.
    sun_pos_t sp;
    sun_position(day0 + 43200, &sp);
    double noon_min = 720.0 - 4.0 * lon_deg - sp.eot_min;
    sun_position(day0 + (time_t)(noon_min * 60.0), &sp);
    noon_min = 720.0 - 4.0 * lon_deg - sp.eot_min;

    double lat = DEG2RAD(lat_deg), dec = DEG2RAD(sp.declination_deg);
    double cos_h = (sin(DEG2RAD(-0.833)) - sin(lat) * sin(dec)) / (cos(lat) * cos(dec));
    if (cos_h < -1.0 || cos_h > 1.0) {
        return false;
    }
    double h_min = 4.0 * RAD2DEG(acos(cos_h));
    *rise = day0 + (time_t)((noon_min - h_min) * 60.0);
    *set = day0 + (time_t)((noon_min + h_min) * 60.0);
    return true;
}

void moon_phase(time_t t, double *illum, double *age_days, const char **name)
{
    static const char *names[] = {"New", "Wax cres", "1st qtr", "Wax gib", "Full", "Wan gib", "3rd qtr", "Wan cres"};
    const double synodic = 29.530588853;
    const double ref_new = 947182440.0;   // new moon 2000-01-06 18:14 UTC
    double age = fmod(((double)t - ref_new) / 86400.0, synodic);
    if (age < 0) age += synodic;
    *age_days = age;
    *illum = (1.0 - cos(2.0 * M_PI * age / synodic)) / 2.0;
    *name = names[(int)(age / synodic * 8.0 + 0.5) % 8];
}

long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

time_t utc_parse_iso(const char *s)
{
    int Y, M, D, h, m, sec;
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return 0;
    return (time_t)days_from_civil(Y, M, D) * 86400 + h * 3600 + m * 60 + sec;
}

void latlon_to_maidenhead(double lat, double lon, char out[7])
{
    double x = lon + 180.0, y = lat + 90.0;
    if (x < 0) x = 0;
    if (x >= 360) x = 359.9999;
    if (y < 0) y = 0;
    if (y >= 180) y = 179.9999;
    out[0] = 'A' + (int)(x / 20);
    out[1] = 'A' + (int)(y / 10);
    out[2] = '0' + (int)(fmod(x, 20) / 2);
    out[3] = '0' + (int)fmod(y, 10);
    out[4] = 'a' + (int)(fmod(x, 2) * 12);
    out[5] = 'a' + (int)(fmod(y, 1) * 24);
    out[6] = '\0';
}

bool maidenhead_to_latlon(const char *grid, double *lat_deg, double *lon_deg)
{
    size_t n = strlen(grid);
    if (n < 4) {
        return false;
    }
    int f0 = toupper((unsigned char)grid[0]) - 'A', f1 = toupper((unsigned char)grid[1]) - 'A';
    int s0 = grid[2] - '0', s1 = grid[3] - '0';
    if (f0 < 0 || f0 > 17 || f1 < 0 || f1 > 17 || s0 < 0 || s0 > 9 || s1 < 0 || s1 > 9) {
        return false;
    }
    double lon = -180.0 + f0 * 20.0 + s0 * 2.0;
    double lat = -90.0 + f1 * 10.0 + s1 * 1.0;
    if (n >= 6) {
        int t0 = tolower((unsigned char)grid[4]) - 'a', t1 = tolower((unsigned char)grid[5]) - 'a';
        if (t0 < 0 || t0 > 23 || t1 < 0 || t1 > 23) {
            return false;
        }
        lon += (t0 + 0.5) * (2.0 / 24.0);
        lat += (t1 + 0.5) * (1.0 / 24.0);
    } else {
        lon += 1.0;
        lat += 0.5;
    }
    *lat_deg = lat;
    *lon_deg = lon;
    return true;
}
