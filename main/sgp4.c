#include "sgp4.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// WGS-72 constants, as SGP4 element sets are generated with them.
#define RE_KM   6378.135
#define MU      398600.8
#define J2      0.001082616
#define J3     -0.00000253881
#define J4     -0.00000165597
#define TWO_PI  (2.0 * M_PI)
#define DEG     (M_PI / 180.0)

static const double XKE = 0.07436691613317342;   // 60 / sqrt(RE^3 / MU), per minute
#define J3OJ2 (J3 / J2)
#define X2O3  (2.0 / 3.0)

// Fixed-column TLE field to double.
static double field(const char *line, int start, int len)
{
    char buf[24];
    memcpy(buf, line + start, len);
    buf[len] = '\0';
    return atof(buf);
}

static double implied_exp(const char *line, int start)
{
    // e.g. " 12345-3" -> 0.12345e-3
    char mant[8], buf[24];
    int sign = line[start] == '-' ? -1 : 1;
    memcpy(mant, line + start + 1, 5);
    mant[5] = '\0';
    int ex = atoi((char[]){line[start + 6], line[start + 7], '\0'});
    snprintf(buf, sizeof(buf), "0.%se%d", mant, ex);
    return sign * atof(buf);
}

static double days_from_civil(int y, int m, int d)
{
    // Days since 1970-01-01 (Howard Hinnant's algorithm).
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097.0 + (double)doe - 719468.0;
}

static bool checksum_ok(const char *line)
{
    int sum = 0;
    for (int i = 0; i < 68; i++) {
        if (line[i] >= '0' && line[i] <= '9') sum += line[i] - '0';
        else if (line[i] == '-') sum += 1;
    }
    return line[68] - '0' == sum % 10;
}

bool sgp4_init_tle(sgp4_sat_t *s, const char *l1, const char *l2)
{
    if (strlen(l1) < 69 || strlen(l2) < 69 || l1[0] != '1' || l2[0] != '2' || !checksum_ok(l1) || !checksum_ok(l2)) {
        return false;
    }
    memset(s, 0, sizeof(*s));

    int yy = (int)field(l1, 18, 2);
    double day = field(l1, 20, 12);
    int year = yy < 57 ? 2000 + yy : 1900 + yy;
    s->epoch_unix = (days_from_civil(year, 1, 1) + day - 1.0) * 86400.0;
    s->bstar = implied_exp(l1, 53);

    s->inclo = field(l2, 8, 8) * DEG;
    s->nodeo = field(l2, 17, 8) * DEG;
    char ecc[16] = "0.";
    memcpy(ecc + 2, l2 + 26, 7);
    s->ecco = atof(ecc);
    s->argpo = field(l2, 34, 8) * DEG;
    s->mo = field(l2, 43, 8) * DEG;
    double no_kozai = field(l2, 52, 11) * TWO_PI / 1440.0;   // rev/day -> rad/min

    // ---- initl: recover the original mean motion (Brouwer) from the Kozai value ----
    double eccsq = s->ecco * s->ecco;
    double omeosq = 1.0 - eccsq;
    double rteosq = sqrt(omeosq);
    double cosio = cos(s->inclo), cosio2 = cosio * cosio;
    double ak = pow(XKE / no_kozai, X2O3);
    double d1 = 0.75 * J2 * (3.0 * cosio2 - 1.0) / (rteosq * omeosq);
    double del = d1 / (ak * ak);
    double adel = ak * (1.0 - del * del - del * (1.0 / 3.0 + 134.0 * del * del / 81.0));
    del = d1 / (adel * adel);
    s->no = no_kozai / (1.0 + del);

    double ao = pow(XKE / s->no, X2O3);
    double sinio = sin(s->inclo);
    double po = ao * omeosq;
    double con42 = 1.0 - 5.0 * cosio2;
    s->con41 = -con42 - cosio2 - cosio2;
    double posq = po * po;
    double rp = ao * (1.0 - s->ecco);

    if (TWO_PI / s->no >= 225.0) {
        return false;   // deep space: needs SDP4, not supported
    }

    // ---- sgp4init ----
    double ss = 78.0 / RE_KM + 1.0;
    double qzms2t = pow((120.0 - 78.0) / RE_KM, 4);
    s->isimp = rp < (220.0 / RE_KM + 1.0);
    double sfour = ss, qzms24 = qzms2t;
    double perige = (rp - 1.0) * RE_KM;
    if (perige < 156.0) {
        sfour = perige - 78.0;
        if (perige < 98.0) sfour = 20.0;
        qzms24 = pow((120.0 - sfour) / RE_KM, 4);
        sfour = sfour / RE_KM + 1.0;
    }
    double pinvsq = 1.0 / posq;
    double tsi = 1.0 / (ao - sfour);
    s->eta = ao * s->ecco * tsi;
    double etasq = s->eta * s->eta;
    double eeta = s->ecco * s->eta;
    double psisq = fabs(1.0 - etasq);
    double coef = qzms24 * pow(tsi, 4);
    double coef1 = coef / pow(psisq, 3.5);
    double cc2 = coef1 * s->no * (ao * (1.0 + 1.5 * etasq + eeta * (4.0 + etasq)) +
                 0.375 * J2 * tsi / psisq * s->con41 * (8.0 + 3.0 * etasq * (8.0 + etasq)));
    s->cc1 = s->bstar * cc2;
    double cc3 = 0.0;
    if (s->ecco > 1.0e-4) cc3 = -2.0 * coef * tsi * J3OJ2 * s->no * sinio / s->ecco;
    s->x1mth2 = 1.0 - cosio2;
    s->cc4 = 2.0 * s->no * coef1 * ao * omeosq *
             (s->eta * (2.0 + 0.5 * etasq) + s->ecco * (0.5 + 2.0 * etasq) -
              J2 * tsi / (ao * psisq) *
                  (-3.0 * s->con41 * (1.0 - 2.0 * eeta + etasq * (1.5 - 0.5 * eeta)) +
                   0.75 * s->x1mth2 * (2.0 * etasq - eeta * (1.0 + etasq)) * cos(2.0 * s->argpo)));
    s->cc5 = 2.0 * coef1 * ao * omeosq * (1.0 + 2.75 * (etasq + eeta) + eeta * etasq);

    double cosio4 = cosio2 * cosio2;
    double temp1 = 1.5 * J2 * pinvsq * s->no;
    double temp2 = 0.5 * temp1 * J2 * pinvsq;
    double temp3 = -0.46875 * J4 * pinvsq * pinvsq * s->no;
    s->mdot = s->no + 0.5 * temp1 * rteosq * s->con41 + 0.0625 * temp2 * rteosq * (13.0 - 78.0 * cosio2 + 137.0 * cosio4);
    s->argpdot = -0.5 * temp1 * con42 + 0.0625 * temp2 * (7.0 - 114.0 * cosio2 + 395.0 * cosio4) +
                 temp3 * (3.0 - 36.0 * cosio2 + 49.0 * cosio4);
    double xhdot1 = -temp1 * cosio;
    s->nodedot = xhdot1 + (0.5 * temp2 * (4.0 - 19.0 * cosio2) + 2.0 * temp3 * (3.0 - 7.0 * cosio2)) * cosio;
    s->omgcof = s->bstar * cc3 * cos(s->argpo);
    s->xmcof = s->ecco > 1.0e-4 ? -X2O3 * coef * s->bstar / eeta : 0.0;
    s->nodecf = 3.5 * omeosq * xhdot1 * s->cc1;
    s->t2cof = 1.5 * s->cc1;
    double den = fabs(cosio + 1.0) > 1.5e-12 ? 1.0 + cosio : 1.5e-12;
    s->xlcof = -0.25 * J3OJ2 * sinio * (3.0 + 5.0 * cosio) / den;
    s->aycof = -0.5 * J3OJ2 * sinio;
    s->delmo = pow(1.0 + s->eta * cos(s->mo), 3);
    s->sinmao = sin(s->mo);
    s->x7thm1 = 7.0 * cosio2 - 1.0;

    if (!s->isimp) {
        double cc1sq = s->cc1 * s->cc1;
        s->d2 = 4.0 * ao * tsi * cc1sq;
        double temp = s->d2 * tsi * s->cc1 / 3.0;
        s->d3 = (17.0 * ao + sfour) * temp;
        s->d4 = 0.5 * temp * ao * tsi * (221.0 * ao + 31.0 * sfour) * s->cc1;
        s->t3cof = s->d2 + 2.0 * cc1sq;
        s->t4cof = 0.25 * (3.0 * s->d3 + s->cc1 * (12.0 * s->d2 + 10.0 * cc1sq));
        s->t5cof = 0.2 * (3.0 * s->d4 + 12.0 * s->cc1 * s->d3 + 6.0 * s->d2 * s->d2 + 15.0 * cc1sq * (2.0 * s->d2 + cc1sq));
    }
    return true;
}

bool sgp4_position(const sgp4_sat_t *s, double unix_time, double r[3])
{
    double t = (unix_time - s->epoch_unix) / 60.0;   // minutes since epoch

    double xmdf = s->mo + s->mdot * t;
    double argpdf = s->argpo + s->argpdot * t;
    double nodedf = s->nodeo + s->nodedot * t;
    double argpm = argpdf, mm = xmdf;
    double t2 = t * t;
    double nodem = nodedf + s->nodecf * t2;
    double tempa = 1.0 - s->cc1 * t;
    double tempe = s->bstar * s->cc4 * t;
    double templ = s->t2cof * t2;

    if (!s->isimp) {
        double delomg = s->omgcof * t;
        double delm = s->xmcof * (pow(1.0 + s->eta * cos(xmdf), 3) - s->delmo);
        double temp = delomg + delm;
        mm = xmdf + temp;
        argpm = argpdf - temp;
        double t3 = t2 * t, t4 = t3 * t;
        tempa = tempa - s->d2 * t2 - s->d3 * t3 - s->d4 * t4;
        tempe = tempe + s->bstar * s->cc5 * (sin(mm) - s->sinmao);
        templ = templ + s->t3cof * t3 + t4 * (s->t4cof + t * s->t5cof);
    }

    double am = pow(XKE / s->no, X2O3) * tempa * tempa;
    double nm = XKE / pow(am, 1.5);
    double em = s->ecco - tempe;
    if (em >= 1.0 || em < -0.001 || am < 0.95) {
        return false;   // decayed or diverged
    }
    if (em < 1.0e-6) em = 1.0e-6;
    mm = mm + s->no * templ;
    double xlm = mm + argpm + nodem;
    nodem = fmod(nodem, TWO_PI);
    argpm = fmod(argpm, TWO_PI);
    xlm = fmod(xlm, TWO_PI);
    mm = fmod(xlm - argpm - nodem, TWO_PI);

    double sinim = sin(s->inclo), cosim = cos(s->inclo);

    // Long-period periodics
    double axnl = em * cos(argpm);
    double temp = 1.0 / (am * (1.0 - em * em));
    double aynl = em * sin(argpm) + temp * s->aycof;
    double xl = mm + argpm + nodem + temp * s->xlcof * axnl;

    // Kepler's equation
    double u = fmod(xl - nodem, TWO_PI);
    double eo1 = u, tem5 = 9999.9, sineo1 = 0, coseo1 = 0;
    for (int ktr = 1; fabs(tem5) >= 1.0e-12 && ktr <= 10; ktr++) {
        sineo1 = sin(eo1);
        coseo1 = cos(eo1);
        tem5 = 1.0 - coseo1 * axnl - sineo1 * aynl;
        tem5 = (u - aynl * coseo1 + axnl * sineo1 - eo1) / tem5;
        if (fabs(tem5) >= 0.95) tem5 = tem5 > 0.0 ? 0.95 : -0.95;
        eo1 += tem5;
    }

    // Short-period periodics
    double ecose = axnl * coseo1 + aynl * sineo1;
    double esine = axnl * sineo1 - aynl * coseo1;
    double el2 = axnl * axnl + aynl * aynl;
    double pl = am * (1.0 - el2);
    if (pl < 0.0) {
        return false;
    }
    double rl = am * (1.0 - ecose);
    double betal = sqrt(1.0 - el2);
    temp = esine / (1.0 + betal);
    double sinu = am / rl * (sineo1 - aynl - axnl * temp);
    double cosu = am / rl * (coseo1 - axnl + aynl * temp);
    double su = atan2(sinu, cosu);
    double sin2u = (cosu + cosu) * sinu;
    double cos2u = 1.0 - 2.0 * sinu * sinu;
    temp = 1.0 / pl;
    double temp1 = 0.5 * J2 * temp;
    double temp2 = temp1 * temp;

    double mrt = rl * (1.0 - 1.5 * temp2 * betal * s->con41) + 0.5 * temp1 * s->x1mth2 * cos2u;
    su = su - 0.25 * temp2 * s->x7thm1 * sin2u;
    double xnode = nodem + 1.5 * temp2 * cosim * sin2u;
    double xinc = s->inclo + 1.5 * temp2 * cosim * sinim * cos2u;
    (void)nm;

    double sinsu = sin(su), cossu = cos(su);
    double snod = sin(xnode), cnod = cos(xnode);
    double sini = sin(xinc), cosi = cos(xinc);
    double xmx = -snod * cosi, xmy = cnod * cosi;
    double ux = xmx * sinsu + cnod * cossu;
    double uy = xmy * sinsu + snod * cossu;
    double uz = sini * sinsu;

    if (mrt < 1.0) {
        return false;   // below the surface
    }
    r[0] = mrt * ux * RE_KM;
    r[1] = mrt * uy * RE_KM;
    r[2] = mrt * uz * RE_KM;
    return true;
}

// Greenwich mean sidereal time (IAU 1982), radians.
static double gmst(double unix_time)
{
    double jd = unix_time / 86400.0 + 2440587.5;
    double tut1 = (jd - 2451545.0) / 36525.0;
    double sec = -6.2e-6 * tut1 * tut1 * tut1 + 0.093104 * tut1 * tut1 +
                 (876600.0 * 3600.0 + 8640184.812866) * tut1 + 67310.54841;
    double g = fmod(sec * DEG / 240.0, TWO_PI);
    return g < 0 ? g + TWO_PI : g;
}

// TEME to earth-fixed, ignoring polar motion (metre-level, far below what the map can show).
static void teme_to_ecef(const double r[3], double unix_time, double e[3])
{
    double g = gmst(unix_time), c = cos(g), sn = sin(g);
    e[0] = c * r[0] + sn * r[1];
    e[1] = -sn * r[0] + c * r[1];
    e[2] = r[2];
}

bool sgp4_subpoint(const sgp4_sat_t *s, double unix_time, double *lat_deg, double *lon_deg, double *alt_km)
{
    double r[3], e[3];
    if (!sgp4_position(s, unix_time, r)) {
        return false;
    }
    teme_to_ecef(r, unix_time, e);
    // Geodetic latitude on WGS-84 by fixed-point iteration.
    const double a = 6378.137, f = 1.0 / 298.257223563, e2 = f * (2.0 - f);
    double p = sqrt(e[0] * e[0] + e[1] * e[1]);
    double lat = atan2(e[2], p), h = 0;
    for (int i = 0; i < 5; i++) {
        double sl = sin(lat);
        double n = a / sqrt(1.0 - e2 * sl * sl);
        h = p / cos(lat) - n;
        lat = atan2(e[2], p * (1.0 - e2 * n / (n + h)));
    }
    *lat_deg = lat / DEG;
    *lon_deg = atan2(e[1], e[0]) / DEG;
    if (alt_km) *alt_km = h;
    return true;
}

bool sgp4_elevation(const sgp4_sat_t *s, double unix_time, double obs_lat_deg, double obs_lon_deg, double *el_deg)
{
    double r[3], e[3];
    if (!sgp4_position(s, unix_time, r)) {
        return false;
    }
    teme_to_ecef(r, unix_time, e);
    const double a = 6378.137, f = 1.0 / 298.257223563, e2 = f * (2.0 - f);
    double la = obs_lat_deg * DEG, lo = obs_lon_deg * DEG;
    double n = a / sqrt(1.0 - e2 * sin(la) * sin(la));
    double o[3] = {n * cos(la) * cos(lo), n * cos(la) * sin(lo), n * (1.0 - e2) * sin(la)};
    double d[3] = {e[0] - o[0], e[1] - o[1], e[2] - o[2]};
    double up[3] = {cos(la) * cos(lo), cos(la) * sin(lo), sin(la)};
    double range = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    *el_deg = asin((d[0] * up[0] + d[1] * up[1] + d[2] * up[2]) / range) / DEG;
    return true;
}
