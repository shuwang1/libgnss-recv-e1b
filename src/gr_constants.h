/*
 * gr_constants.h — physical and scale constants for the Galileo E1-B receiver.
 *
 * Ported from gnss-rcv/src/constants.rs. The navigation-message LSB scales are
 * negative powers of two (exact in double), computed via P2(n) = 2^-n.
 */
#ifndef GR_CONSTANTS_H
#define GR_CONSTANTS_H

/* 2^-n as an exact double (n < 64). */
#define GR_P2(n) (1.0 / (double)(1ULL << (n)))

/* L1/E1 carrier frequency (Hz) — shared by GPS L1 C/A, Galileo E1, SBAS L1. */
#define GR_L1_HZ 1575420000.0
/* Galileo E5a carrier (Hz) — second band (unused in the E1-B chain). */
#define GR_E5A_HZ 1176450000.0

/* Seconds in a GPS/GST week — modulus for time-of-week arithmetic. */
#define GR_SECONDS_PER_WEEK 604800u
#define GR_HALF_WEEK_SECONDS (GR_SECONDS_PER_WEEK / 2.0)

/* Galileo I/NAV navigation-parameter LSB scales (see galileo_inav.rs). */
#define GR_P2_2  GR_P2(2)   /* Galileo iono ai0            */
#define GR_P2_5  GR_P2(5)
#define GR_P2_8  GR_P2(8)   /* Galileo iono ai1            */
#define GR_P2_15 GR_P2(15)  /* Galileo iono ai2            */
#define GR_P2_19 GR_P2(19)
#define GR_P2_20 GR_P2(20)
#define GR_P2_21 GR_P2(21)
#define GR_P2_23 GR_P2(23)
#define GR_P2_29 GR_P2(29)
#define GR_P2_30 GR_P2(30)
#define GR_P2_31 GR_P2(31)
#define GR_P2_32 GR_P2(32)  /* Galileo BGD                 */
#define GR_P2_33 GR_P2(33)
#define GR_P2_34 GR_P2(34)  /* Galileo af0                 */
#define GR_P2_35 GR_P2(35)  /* Galileo GGTO A0G            */
#define GR_P2_43 GR_P2(43)
#define GR_P2_46 GR_P2(46)  /* Galileo af1                 */
#define GR_P2_50 GR_P2(50)
#define GR_P2_51 GR_P2(51)  /* Galileo GGTO A1G            */
#define GR_P2_59 GR_P2(59)  /* Galileo af2                 */

/*
 * Semicircles -> radians for broadcast orbit/clock parameters. Deliberately the
 * TRUNCATED pi mandated by the Galileo OS SIS ICD / IS-GPS-200 — the ground
 * segment fits the ephemeris with exactly this value, so the receiver must use
 * it too. Do NOT "increase its precision". True M_PI is used for carrier/FFT.
 */
#define GR_SC2RAD 3.1415926535898

#define GR_SPEED_OF_LIGHT 299792458.0
#define GR_EARTH_MU_GAL 3.986004418e14      /* GTRF mu (Galileo OS SIS ICD) */
#define GR_EARTH_ROTATION_RATE 7.2921151467e-5  /* Omega_e (rad/s)          */

#endif /* GR_CONSTANTS_H */
