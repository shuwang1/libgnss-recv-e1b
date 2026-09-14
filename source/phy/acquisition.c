/*
 * acquisition.c — Galileo E1-B FFT-based acquisition using libgnss-util.
 *
 * Doppler × code-phase search using FFT correlation with the BOC(1,1)
 * replica. Non-coherent accumulation over T_ACQ seconds, peak detection,
 * CN0 estimation, and a lock decision returned to the channel state
 * machine (which performs the transitions).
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

void e1b_acq_reset_grid( E1B_Acquisition_t *acq )
{
    if ( acq && acq->cpt )
    {
        acquisition_compute_reset_power( acq->cpt, acq->cfg.nfreqbin );
    }
}

/* === state transitions === */

static void acquisition_start(E1B_Channel_t *ch)
{
    e1b_acq_reset_grid( &ch->acq );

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

bool e1b_acquisition_process (
        E1B_Acquisition_t *acq,
        const Complex_f_t *window,
        double code_sec,
        int code_len,
        e1b_acq_result_t *out )
{
    if ( !acq || !acq->cpt || !window || !out ) { return false; }

    const int nfreqbin = acq->cfg.nfreqbin;
    const int code_sp  = acq->cpt->codelen_sample;

    /* Execute 1D Parallel Code Phase Search across all Doppler bins for this code period */
    if (acquisition_proc( &acq->cfg, window, (size_t) code_sp ) != 0)
    {
        return false;
    }

    acq->num_periods += 1;
    if ( acq->num_periods * code_sec < T_ACQ ) return false;

    /* Dwell time T_ACQ reached: evaluate 2D correlation surface */
    Acquisition_Peak_t peak;
    int exclusion_window = (int) llround( (double) code_sp / (double) code_len * 2.0 );
    if (exclusion_window < 4)
    {
        exclusion_window = 4;
    }

    if (search_peak( &peak, &acq->cfg, acq->cpt->powerspectrum,
                     code_sp, nfreqbin, exclusion_window) != 0)
    {
        if ( acq->num_fails < 0xffffffffu) acq->num_fails++;
        out->locked = false;
        return true;
    }

    /* Sub-bin Doppler (Hz) relative to the fi-centered grid (see
     * calc_doppler_in_Hz); tracking mixes at fi + doppler_hz to match. */
    double doppler_hz = (double) calc_doppler_in_Hz(peak.estimated_doppler_bin,
                                                    acq->cfg.fmaxdoppler,
                                                    nfreqbin);

    /* libgnss-util 28719ad restated the correlation convention: the row
     * index IS the lag - "a replica delayed by d peaks at index d, not at
     * (N - d)... Consumers that place a correlator at a window offset should
     * pass this index straight through". The old circular-grid habit of
     * handing tracking code_sp - peak starts the loop on the mirrored code
     * phase (two periods apart whenever the epoch is mid-window), which the
     * DLL cannot recover from at BOC sidelobe spacing. Sub-chip
     * interpolation is kept. */
    double code_offset = fmod((double) peak.code_phase_interp, (double) code_sp);
    if (code_offset < 0.0) code_offset += code_sp;

    double cn0 = (double) calc_cn0_in_dB( peak.pnr, (float) code_sec );
    acq->cn0  = cn0;
    acq->pspr = (double) peak.pspr;
    acq->pnr  = (double) peak.pnr;

    out->locked          = (cn0 >= CN0_THRESHOLD_LOCKED) &&
                           ((double) peak.pspr >= PSPR_MIN_THRESHOLD);
    out->doppler_hz      = doppler_hz;
    out->code_off_sec    = code_offset / (double) code_sp * code_sec;
    out->code_offset_idx = (int) llround(code_offset) % code_sp;
    out->cn0             = cn0;
    out->pspr            = (double) peak.pspr;
    out->pnr             = (double) peak.pnr;

    /* pspr is INFINITY when no second peak is resolvable (ideal case), so
     * the plain >= gate below covers noise-free synthetics without a bypass. */
    if (!out->locked && acq->num_fails < 0xffffffffu) acq->num_fails++;
    return true;
}
