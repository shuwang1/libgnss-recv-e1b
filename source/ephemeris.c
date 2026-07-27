#include "ephemeris.h"
#include <string.h>

void e1b_ephemeris_init(ephem_t *e, int prn)
{
    memset(e, 0, sizeof(*e));
    e->svid = (uint8_t)prn;
}

bool e1b_ephemeris_is_valid(const ephem_t *e)
{
    /* Uses orbit/clock *values* (never legitimately 0) as the "decoded" signal,
     * NOT toc/toe (genuinely 0 at the Sunday-00:00 week boundary). */
    double A = e->sqrtA * e->sqrtA;
    return e->ts_sec != 0.0        /* timestamped on first decode           */
        && e->toe.week != 0        /* week number (I/NAV word 5)            */
        && A >= 20000000.0         /* semi-major axis decoded (word 1)      */
        && e->ecc < 0.5            /* sanity: real orbits have ecc << 1     */
        && e->inc0 != 0.0          /* inclination (word 2)                  */
        && e->OMGd != 0.0          /* rate of right ascension (word 3)      */
        && e->af[0] != 0.0;        /* clock decoded (word 4)                */
}

int e1b_ephemeris_pages(const ephem_t *e)
{
    return __builtin_popcount(e->eph_mask);
}
