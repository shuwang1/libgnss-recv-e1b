/**
 * @file carrier_noise.c
 * @brief Per-satellite carrier-phase noise from tracking C/N0 (Q11, BUG-UTIL-004).
 *
 * Delegates to the shared gnss_hatch_carrier_std_from_cn0() helper in libgnss-util.
 */
#include "carrier_noise.h"
#include "hatch_filter.h"

double e1b_carrier_std_from_cn0(double cn0_dbhz, double pll_bw_hz,
                                double t_coh_s, double wavelength_m)
{
    return gnss_hatch_carrier_std_from_cn0(cn0_dbhz, pll_bw_hz, t_coh_s, wavelength_m);
}