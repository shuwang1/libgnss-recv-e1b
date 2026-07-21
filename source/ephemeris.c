#include "ephemeris.h"
#include <string.h>

void e1b_ephemeris_init(e1b_ephemeris_t *e, int prn)
{
    memset(e, 0, sizeof(*e));
    e->prn = prn;
}

bool e1b_ephemeris_is_valid(const e1b_ephemeris_t *e)
{
    /* Uses orbit/clock *values* (never legitimately 0) as the "decoded" signal,
     * NOT toc/toe (genuinely 0 at the Sunday-00:00 week boundary). Mirrors
     * Ephemeris::is_valid in ephemeris.rs. */
    return e->ts_sec != 0.0        /* timestamped on first decode           */
        && e->week != 0            /* week number (I/NAV word 5)            */
        && e->a >= 20000000.0      /* semi-major axis decoded (word 1)      */
        && e->ecc < 0.5            /* sanity: real orbits have ecc << 1     */
        && e->i0 != 0.0            /* inclination (word 2/3)                */
        && e->omg_dot != 0.0       /* rate of right ascension (word 3)      */
        && e->f0 != 0.0;           /* clock decoded (word 4)                */
}

int e1b_ephemeris_pages(const e1b_ephemeris_t *e)
{
    return __builtin_popcount(e->eph_mask);
}
