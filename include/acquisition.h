/*
 * acquisition.h — Galileo E1-B FFT-based acquisition.
 *
 * Extracted from channel.c.  The entry point is called from the channel
 * state machine; grid management is shared with channel.c (init/free/idle).
 */
#ifndef E1B_ACQUISITION_H
#define E1B_ACQUISITION_H

#include "channel.h"


/* Free / reset the non-coherent accumulation grid (NULL-safe). */
void e1b_acq_free_grid( E1B_Acquisition_t *acq );

void e1b_acq_reset_grid( E1B_Acquisition_t *acq );

/* Run one code period of FFT-based Doppler × code-phase search. */
void e1b_acquisition_process (
        E1B_Acquisition_t *acq,
        const Complex_f_t *window,
        double code_sec,
        int code_len,
        int code_sp,
        E1B_Channel_t *ch );

#endif /* E1B_ACQUISITION_H */
