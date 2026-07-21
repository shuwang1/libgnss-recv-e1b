/*
 * ephemeris.h — decoded Galileo broadcast ephemeris (orbit + clock).
 *
 * Ported from gnss-rcv/src/{ephemeris.rs,models.rs}, stripped of the Rust
 * gnss_rs::SV / gnss_rtk::Epoch types. Times are kept as raw broadcast fields
 * plus derived GST seconds; the scope of this port stops at emitting the
 * ephemeris, so no orbit propagation / Epoch algebra is needed here.
 */
#ifndef E1B_EPHEMERIS_H
#define E1B_EPHEMERIS_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    int prn;              /* Galileo PRN (E##)                                */

    /* Timing */
    uint32_t tow;         /* time of week (s) from the I/NAV word-5 anchor    */
    double ts_sec;        /* receiver stream time of the first decoded word   */
    uint32_t week;        /* Galileo (GST) week number                        */
    uint32_t toe;         /* reference time, ephemeris (s of week)            */
    uint32_t toc;         /* reference time, clock (s of week)                */

    /* Galileo GST-GPS time offset (GGTO), I/NAV word type 10 */
    double a0g, a1g;
    uint32_t t0g, wn0g;
    bool ggto_valid;

    /* Galileo NeQuick-G ionosphere inputs, I/NAV word type 5 */
    double ai0, ai1, ai2;
    uint8_t iono_storm;
    bool gal_iono_valid;

    /* Identity / health */
    uint32_t iode;        /* issue of data (Galileo IODnav)                   */
    uint32_t sva;         /* SISA index                                       */
    uint32_t svh;         /* SV health (E1-B/E5b flags)                       */

    /* Clock model (s, s/s, s/s^2), reference toc */
    double tgd;           /* BGD E1/E5b (s)                                   */
    double f0, f1, f2;

    /* Orbit (Keplerian + harmonic corrections) */
    double omg;           /* argument of perigee (rad)                        */
    double omg0;          /* longitude of ascending node at weekly epoch (rad)*/
    double omg_dot;       /* rate of right ascension (rad/s)                  */
    double cic, cis;      /* inclination cos/sin harmonic (rad)               */
    double crc, crs;      /* radius cos/sin harmonic (m)                      */
    double cuc, cus;      /* arg-of-latitude cos/sin harmonic (rad)           */
    double i_dot;         /* inclination rate (rad/s)                         */
    double i0;            /* inclination at reference time (rad)              */
    double m0;            /* mean anomaly at reference time (rad)             */
    double a;             /* semi-major axis (m)                              */
    double ecc;           /* eccentricity                                     */
    double deln;          /* mean-motion difference (rad/s)                   */

    /*
     * Decode-progress bitmask: bit n set once I/NAV word type (n) carrying
     * ephemeris has been parsed. Galileo I/NAV word types 1-5 complete the
     * broadcast ephemeris.
     */
    uint8_t eph_mask;
} e1b_ephemeris_t;

void e1b_ephemeris_init(e1b_ephemeris_t *e, int prn);

/* True once orbit+clock decoded into a physically plausible set. */
bool e1b_ephemeris_is_valid(const e1b_ephemeris_t *e);

/* Number of distinct ephemeris-bearing I/NAV words decoded (word types 1-5). */
int e1b_ephemeris_pages(const e1b_ephemeris_t *e);

#endif /* E1B_EPHEMERIS_H */
