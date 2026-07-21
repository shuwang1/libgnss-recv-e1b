/*
 * constants.h — physical and scale constants for the Galileo E1-B receiver.
 *
 * Ported from gnss-rcv/src/constants.rs. The navigation-message LSB scales are
 * negative powers of two (exact in double), computed via P2(n) = 2^-n.
 */
#ifndef E1B_CONSTANTS_H
#define E1B_CONSTANTS_H

/* 2^-n as an exact double (n < 64). */
#define E1B_P2(n) (1.0 / (double)(1ULL << (n)))

/* L1/E1 carrier frequency (Hz) — shared by GPS L1 C/A, Galileo E1, SBAS L1. */
#define E1B_L1_HZ 1575420000.0
/* Galileo E5a carrier (Hz) — second band (unused in the E1-B chain). */
#define E1B_E5A_HZ 1176450000.0

/* Seconds in a GPS/GST week — modulus for time-of-week arithmetic. */
#define E1B_SECONDS_PER_WEEK 604800u
#define E1B_HALF_WEEK_SECONDS (E1B_SECONDS_PER_WEEK / 2.0)

/* Galileo I/NAV navigation-parameter LSB scales (see galileo_inav.rs). */
#define E1B_P2_2  E1B_P2(2)   /* Galileo iono ai0            */
#define E1B_P2_5  E1B_P2(5)
#define E1B_P2_8  E1B_P2(8)   /* Galileo iono ai1            */
#define E1B_P2_15 E1B_P2(15)  /* Galileo iono ai2            */
#define E1B_P2_19 E1B_P2(19)
#define E1B_P2_20 E1B_P2(20)
#define E1B_P2_21 E1B_P2(21)
#define E1B_P2_23 E1B_P2(23)
#define E1B_P2_29 E1B_P2(29)
#define E1B_P2_30 E1B_P2(30)
#define E1B_P2_31 E1B_P2(31)
#define E1B_P2_32 E1B_P2(32)  /* Galileo BGD                 */
#define E1B_P2_33 E1B_P2(33)
#define E1B_P2_34 E1B_P2(34)  /* Galileo af0                 */
#define E1B_P2_35 E1B_P2(35)  /* Galileo GGTO A0G            */
#define E1B_P2_43 E1B_P2(43)
#define E1B_P2_46 E1B_P2(46)  /* Galileo af1                 */
#define E1B_P2_50 E1B_P2(50)
#define E1B_P2_51 E1B_P2(51)  /* Galileo GGTO A1G            */
#define E1B_P2_59 E1B_P2(59)  /* Galileo af2                 */

/*
 * Semicircles -> radians for broadcast orbit/clock parameters. Deliberately the
 * TRUNCATED pi mandated by the Galileo OS SIS ICD / IS-GPS-200 — the ground
 * segment fits the ephemeris with exactly this value, so the receiver must use
 * it too. Do NOT "increase its precision". True M_PI is used for carrier/FFT.
 */
#define E1B_SC2RAD 3.1415926535898

#define E1B_SPEED_OF_LIGHT 299792458.0
#define E1B_EARTH_MU_GAL 3.986004418e14      /* GTRF mu (Galileo OS SIS ICD) */
#define E1B_EARTH_ROTATION_RATE 7.2921151467e-5  /* Omega_e (rad/s)          */

#endif /* E1B_CONSTANTS_H */
