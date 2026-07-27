/*
 * acquisition.c — Galileo E1-B FFT-based acquisition.
 *
 * Doppler × code-phase search using FFT correlation with the BOC(1,1)
 * replica.  Non-coherent accumulation over T_ACQ seconds, peak detection,
 * CN0 estimation, and transition to tracking or back to idle.
 * Extracted from channel.c.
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

/* === grid management === */

void e1b_acq_free_grid(e1b_channel_t *ch)
{
    if (ch->acq.sum_p) {
        for (int i = 0; i < E1B_DOPPLER_SPREAD_BINS; i++)
            free(ch->acq.sum_p[i]);
        free(ch->acq.sum_p);
        ch->acq.sum_p = NULL;
    }
}

/* === state transitions === */

static void acquisition_start(e1b_channel_t *ch)
{
    e1b_acq_free_grid(ch);
    ch->acq.sum_p = (float **)calloc(E1B_DOPPLER_SPREAD_BINS, sizeof(float *));
    if (!ch->acq.sum_p) { e1b_channel_idle_start(ch); return; }
    for (int i = 0; i < E1B_DOPPLER_SPREAD_BINS; i++) {
        ch->acq.sum_p[i] = (float *)calloc((size_t)ch->code_sp, sizeof(float));
        if (!ch->acq.sum_p[i]) { e1b_acq_free_grid(ch); e1b_channel_idle_start(ch); return; }
    }
    ch->acq.num_periods = 0;
    ch->num_idl_periods = 0;
    ch->trk.num_periods = 0;
    ch->state = E1B_ST_ACQ;
}

void e1b_channel_admit_acquisition(e1b_channel_t *ch)
{
    ch->wants_acq = false;
    acquisition_start(ch);
}

/* === acquisition search === */

void e1b_acquisition_process(e1b_channel_t *ch, const e1b_cf_t *window)
{
    const double step_hz = 2.0 * E1B_DOPPLER_SPREAD_HZ / E1B_DOPPLER_SPREAD_BINS;
    const int two_sp = 2 * ch->code_sp;

    for (int b = 0; b < E1B_DOPPLER_SPREAD_BINS; b++) {
        double doppler_hz = -E1B_DOPPLER_SPREAD_HZ + b * step_hz;
        memset(ch->acq.mix, 0, (size_t)ch->acq.n_fft * sizeof(e1b_cf_t));
        memcpy(ch->acq.mix, window, (size_t)two_sp * sizeof(e1b_cf_t));
        e1b_doppler_shift(ch->acq.mix, two_sp, ch->fi + doppler_hz, 0.0, ch->fs);
        pffft_transform_ordered(ch->acq.fft_setup, (const float *)ch->acq.mix,
                                (float *)ch->acq.fftbuf, ch->acq.fft_work, PFFFT_FORWARD);
        for (int k = 0; k < ch->acq.n_fft; k++)
            ch->acq.fftbuf[k] = e1b_cf_mul_conj(ch->acq.fftbuf[k], ch->acq.replica_fft[k]);
        pffft_transform_ordered(ch->acq.fft_setup, (const float *)ch->acq.fftbuf,
                                (float *)ch->acq.mix, ch->acq.fft_work, PFFFT_BACKWARD);
        float *row = ch->acq.sum_p[b];
        for (int k = 0; k < ch->code_sp; k++)
            row[k] += e1b_cf_norm_sqr(ch->acq.mix[k]);
    }

    ch->acq.num_periods += 1;
    if (ch->acq.num_periods * ch->code_sec < T_ACQ)
        return;

    /* Peak over the (Doppler, code-phase) surface + total power for the C/N0. */
    int idx = 0, code_offset_idx = 0;
    double p_peak = 0.0, p_total = 0.0;
    for (int b = 0; b < E1B_DOPPLER_SPREAD_BINS; b++) {
        const float *row = ch->acq.sum_p[b];
        size_t j; float v;
        e1b_max_with_idx(row, (size_t)ch->code_sp, &j, &v);
        if (v > p_peak) { idx = b; p_peak = v; code_offset_idx = (int)j; }
        for (int k = 0; k < ch->code_sp; k++) p_total += row[k];
    }
    double doppler_hz = -E1B_DOPPLER_SPREAD_HZ + idx * step_hz;
    double code_off_sec = (double)code_offset_idx / ch->code_sp * ch->code_sec;
    double p_avg = p_total / ch->code_sp / E1B_DOPPLER_SPREAD_BINS;
    double cn0 = 10.0 * log10((p_peak - p_avg) / p_avg / ch->code_sec);
    ch->acq.cn0 = cn0;

    if (cn0 >= CN0_THRESHOLD_LOCKED) {
        e1b_acq_free_grid(ch);
        e1b_channel_tracking_start(ch, doppler_hz, cn0, code_off_sec, code_offset_idx);
    } else {
        if (ch->acq.num_fails < 0xffffffffu) ch->acq.num_fails++;
        e1b_channel_idle_start(ch);
    }
}
