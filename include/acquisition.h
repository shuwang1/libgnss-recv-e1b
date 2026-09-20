/*
 * acquisition.h — Galileo E1-B FFT-based acquisition.
 *
 * Policy wrapper over the libgnss-util modular PCPS engine
 * (acquisition_config / peak_search). The channel state machine feeds one
 * code period of window and acts on the returned decision once the dwell
 * completes; grid lifetime (create/destroy) is owned by channel.c.
 */
#ifndef E1B_ACQUISITION_H
#define E1B_ACQUISITION_H

#include <stdbool.h>
#include "channel.h"

/* === admission tuning surface ===
 * Declared here rather than file-static in acquisition.c so that a validation
 * gate can report the bar it actually measured against instead of restating a
 * number that may have drifted: tests/validation/test_acq_residual_ghost.c.
 * The reasoning behind each value is in source/phy/acquisition.c.
 */
#define CN0_THRESHOLD_LOCKED 35.0   /* a peak-over-surface-mean detection
                                     * statistic labelled in dB-Hz, not a C/N0 */
#define PSPR_MIN_THRESHOLD   2.0f   /* second-peak ratio; 1.2 admitted a dead
                                     * replica measuring 1.215 (see acquisition.c) */

/* Reset the non-coherent accumulation grid (NULL-safe). */
void e1b_acq_reset_grid( E1B_Acquisition_t *acq );

/* Decision handed back to the channel state machine once dwell completes. */
typedef struct {
    bool   locked;
    bool   pending_confirm;  /* qualified, but needs a second agreeing dwell:
                              * re-search immediately, do not treat as a miss */
    double doppler_hz;
    double code_off_sec;
    int    code_offset_idx;   /* interpolated code offset, rounded (logging only) */
    double cn0;
    double pspr;
    double pnr;
} e1b_acq_result_t;

/* Run one code period of FFT-based Doppler × code-phase search.
 * Returns true once the dwell completes and a decision is made (result
 * filled); false while still accumulating or on invalid input. */
bool e1b_acquisition_process (
        E1B_Acquisition_t *acq,
        const Complex_f_t *window,
        double code_sec,
        int code_len,
        e1b_acq_result_t *out );

#endif /* E1B_ACQUISITION_H */
