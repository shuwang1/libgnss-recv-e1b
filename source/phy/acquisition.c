/*
 * acquisition.c — Galileo E1-B FFT-based acquisition using libgnss-util.
 *
 * Doppler × code-phase search using FFT correlation with the BOC(1,1)
 * replica. Non-coherent accumulation over T_ACQ seconds, peak detection,
 * CN0 estimation, and transition to tracking or back to idle.
 *
 * Delegates core FFT execution and peak search to libgnss-util:
 *   - acquisition_config.h / acquisition_proc()
 *   - peak_search.h / search_peak()
 */
#include "acquisition.h"
#include "tracking.h"
#include "constants.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

/* === tuning constants === */
#define T_ACQ                0.01
#define CN0_THRESHOLD_LOCKED 35.0
#define PSPR_MIN_THRESHOLD   1.2f

/* === grid management === */

void e1b_acq_free_grid( E1B_Acquisition_t *acq )
{
    if ( acq && acq->cpt )
    {
        acquisition_compute_reset_power( acq->cpt, E1B_DOPPLER_SPREAD_BINS );
    }
}

void e1b_acq_reset_grid( E1B_Channel_t *ch )
{
    if ( ch && ch->acq.cpt )
    {
        acquisition_compute_reset_power( ch->acq.cpt, E1B_DOPPLER_SPREAD_BINS );
    }
}

/* === state transitions === */

static void acquisition_start(E1B_Channel_t *ch)
{
    e1b_acq_reset_grid( ch );

    ch->acq.num_periods = 0;
    ch->num_idl_periods = 0;
    ch->trk.num_periods = 0;
    ch->state = E1B_ST_ACQ;
}

void e1b_channel_admit_acquisition(E1B_Channel_t *ch)
{
    ch->wants_acq = false;
    acquisition_start(ch);
}

/* === acquisition search === */

void e1b_acquisition_process(E1B_Channel_t *ch, const Complex_f_t *window)
{
    if (!ch || !ch->acq.cpt || !window) {
        return;
    }

    /* Execute 1D Parallel Code Phase Search across all Doppler bins for this code period */
    if (acquisition_proc(&ch->acq.cfg, window, (size_t) ch->code_sp) != 0) {
        return;
    }

    ch->acq.num_periods += 1;
    if (ch->acq.num_periods * ch->code_sec < T_ACQ)
        return;

    /* Dwell time T_ACQ reached: evaluate 2D correlation surface */
    Acquisition_Peak_t peak;
    int exclusion_window = (int) llround((double) ch->code_sp / (double) ch->code_len * 2.0);
    if (exclusion_window < 4) {
        exclusion_window = 4;
    }

    if (search_peak(&peak, &ch->acq.cfg, ch->acq.cpt->powerspectrum, ch->code_sp, exclusion_window) != 0) {
        if (ch->acq.num_fails < 0xffffffffu) ch->acq.num_fails++;
        e1b_channel_idle_start(ch);
        return;
    }

    /* Extract relative Doppler frequency (Hz) and code phase offset (s).
     * For circular cross-correlation IFFT(S * C*), the delay tau of s(t+tau)
     * corresponds to index (N - peak_index) % N where N = code_sp. */
    double doppler_hz = (double) peak.estimated_doppler_hz - ch->fi;
    int code_offset_idx = (ch->code_sp - peak.code_phase_sample) % ch->code_sp;
    double code_off_sec = (double) code_offset_idx / (double) ch->code_sp * ch->code_sec;

    /* Compute C/N0 from Peak-to-Noise Ratio (PNR) */
    double cn0 = 0.0;
    if (peak.noise_floor > 1e-12f && peak.peak_power > peak.noise_floor) {
        cn0 = 10.0 * log10(((double) peak.peak_power - (double) peak.noise_floor) / (double) peak.noise_floor / ch->code_sec);
    }
    ch->acq.cn0 = cn0;
    ch->acq.pspr = (double) peak.pspr;
    ch->acq.pnr = (double) peak.pnr;

    /* Validate detection threshold and false-lock rejection metric (PSPR) */
    if (cn0 >= CN0_THRESHOLD_LOCKED && (peak.pspr >= PSPR_MIN_THRESHOLD || peak.pspr == 0.0f)) {
        e1b_channel_tracking_start(ch, doppler_hz, cn0, code_off_sec, code_offset_idx);
    } else {
        if (ch->acq.num_fails < 0xffffffffu) ch->acq.num_fails++;
        e1b_channel_idle_start(ch);
    }
}
