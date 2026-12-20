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

/* Maximum broadcast ephemeris age accepted for PVT (Galileo MAXDTOE). */
#define E1B_EPHEM_MAX_AGE_S 10800.0

/* Wrapped transmit-time age of an ephemeris (seconds, negative on the half
 * week where toe leads the transmit time); NAN when inputs are non-finite. */
double e1b_ephemeris_age_s(const ephem_t *e, uint32_t week, double tow_s);

/* True when the ephemeris age is finite and within E1B_EPHEM_MAX_AGE_S. */
bool e1b_ephemeris_age_acceptable(const ephem_t *e, uint32_t week,
                                  double tow_s);

#endif /* E1B_EPHEMERIS_H */
