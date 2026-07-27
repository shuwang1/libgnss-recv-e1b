/*
 * ephemeris.h — Galileo E1-B ephemeris utilities.
 *
 * The ephemeris struct (ephem_t) comes from libgnss-ephemeris.  This header
 * adds the receiver-specific helpers: init, validity check, and page count.
 */
#ifndef E1B_EPHEMERIS_H
#define E1B_EPHEMERIS_H

#include "../lib/libgnss-ephemeris/include/ephemeris.h"

/* Initialize an ephemeris struct for a given PRN (zeroes all fields). */
void e1b_ephemeris_init(ephem_t *e, int prn);

/* True once orbit+clock decoded into a physically plausible set. */
bool e1b_ephemeris_is_valid(const ephem_t *e);

/* Number of distinct ephemeris-bearing I/NAV words decoded (word types 1-5). */
int e1b_ephemeris_pages(const ephem_t *e);

#endif /* E1B_EPHEMERIS_H */
