#include "ephemeris.h"
#include <math.h>
#include <string.h>

void e1b_ephemeris_init(ephem_t *e, int prn)
{
    memset(e, 0, sizeof(*e));
    e->svid = (uint8_t)prn;
}

bool e1b_ephemeris_is_valid(const ephem_t *e)
{
    /* Accept atomically staged Words 1-5 (eph_mask == 0x3E) even when af0 is
     * legitimately zero, while preserving field-based validity for legacy
     * fixtures that populate orbit/clock values without setting eph_mask. */
    double A = e->sqrtA * e->sqrtA;
    bool has_clock = ((e->eph_mask & 0x3Eu) == 0x3Eu) || (e->af[0] != 0.0);
    return e->ts_sec != 0.0        /* timestamped on first decode           */
        && e->toe.week != 0        /* week number (I/NAV word 5)            */
        && A >= 20000000.0         /* semi-major axis decoded (word 1)      */
        && e->ecc < 0.5            /* sanity: real orbits have ecc << 1     */
        && e->inc0 != 0.0          /* inclination (word 2)                  */
        && e->OMGd != 0.0          /* rate of right ascension (word 3)      */
        && has_clock;              /* clock decoded (word 4)                */
}

int e1b_ephemeris_pages(const ephem_t *e)
{
    return __builtin_popcount(e->eph_mask);
}


double e1b_ephemeris_age_s(const ephem_t *e, uint32_t week, double tow_s)
{
    if (!e || !isfinite(tow_s))
        return NAN;
    double age = ((double)week - (double)e->toe.week) * 604800.0 +
                 (tow_s - e->toe.sec);
    if (!isfinite(age))
        return NAN;
    while (age > 302400.0) age -= 604800.0;
    while (age < -302400.0) age += 604800.0;
    return age;
}

bool e1b_ephemeris_age_acceptable(const ephem_t *e, uint32_t week,
                                  double tow_s)
{
    double age = e1b_ephemeris_age_s(e, week, tow_s);
    return isfinite(age) && fabs(age) <= E1B_EPHEM_MAX_AGE_S;
}
