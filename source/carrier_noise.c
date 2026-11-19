/**
 * @file carrier_noise.c
 * @brief Per-satellite carrier-phase noise from tracking C/N0 (Q11, BUG-UTIL-004 follow-up).
 */
#include "carrier_noise.h"
#include <math.h>

#define CARRIER_NOISE_PI 3.14159265358979323846
#define CARRIER_STD_MIN_M 5e-4   /* 0.5 mm floor */
#define CARRIER_STD_MAX_M 5e-2   /* 5 cm ceiling */

double e1b_carrier_std_from_cn0(double cn0_dbhz, double pll_bw_hz,
                                double t_coh_s, double wavelength_m)
{
    if (!isfinite(cn0_dbhz) || cn0_dbhz < 20.0 || cn0_dbhz > 60.0) return 0.0;
    if (!isfinite(pll_bw_hz) || pll_bw_hz <= 0.0) return 0.0;
    if (!isfinite(t_coh_s) || t_coh_s <= 0.0) return 0.0;
    if (!isfinite(wavelength_m) || wavelength_m <= 0.0) return 0.0;

    double cn0_lin = pow(10.0, cn0_dbhz / 10.0);
    double var_cycles = (pll_bw_hz / cn0_lin) *
                        (1.0 + 1.0 / (2.0 * t_coh_s * cn0_lin));
    double std_m = (wavelength_m / (2.0 * CARRIER_NOISE_PI)) * sqrt(var_cycles);

    if (std_m < CARRIER_STD_MIN_M) std_m = CARRIER_STD_MIN_M;
    if (std_m > CARRIER_STD_MAX_M) std_m = CARRIER_STD_MAX_M;
    return std_m;
}