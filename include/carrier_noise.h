/**
 * @file carrier_noise.h
 * @brief Per-satellite carrier-phase noise from tracking C/N0 (Q11, BUG-UTIL-004 follow-up).
 *
 * Derives the carrier-phase measurement noise std sigma_c for the Hatch
 * filter's slip-detection floors from the tracking loop's C/N0 estimate,
 * PLL noise bandwidth and coherent integration time. Receiver-local: the
 * value is preset on the per-satellite Hatch filter via
 * gnss_hatch_filter_set_carrier_std() before the PVT solve; no shared
 * library change is involved.
 */
#ifndef E1B_CARRIER_NOISE_H
#define E1B_CARRIER_NOISE_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief PLL thermal-noise carrier-phase jitter std (m).
 *
 * Model (Kaplan/Underwood, PLL thermal-noise phase jitter):
 *   cn0_lin = 10^(cn0_dbhz/10)
 *   sigma_c = (lambda / 2*pi) * sqrt( (B_n/cn0_lin) * (1 + 1/(2*T_coh*cn0_lin)) )
 *
 * @param cn0_dbhz    Tracking C/N0 estimate (dB-Hz).
 * @param pll_bw_hz   Locked PLL noise bandwidth B_n (Hz).
 * @param t_coh_s     Coherent integration time (s), typically the code period.
 * @param wavelength_m Carrier wavelength (m).
 * @return sigma_c in meters, clamped to [0.5 mm, 5 cm]; 0.0 when any input is
 *         invalid or C/N0 is outside [20, 60] dB-Hz (caller should then leave
 *         the Hatch bank default in place).
 */
double e1b_carrier_std_from_cn0(double cn0_dbhz, double pll_bw_hz,
                                double t_coh_s, double wavelength_m);

#ifdef __cplusplus
}
#endif

#endif /* E1B_CARRIER_NOISE_H */