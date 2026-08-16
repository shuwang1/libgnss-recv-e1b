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
#include "mixers.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

/* === tuning constants === */
#define T_ACQ                0.01
#define CN0_THRESHOLD_LOCKED 35.0

/* === grid management === */

void e1b_acq_free_grid(E1B_Channel_t *ch)
{
    if (ch->acq.sum_grid) {
        free(ch->acq.sum_grid);
        ch->acq.sum_grid = NULL;
    }
}

/* === state transitions === */

static void acquisition_start(E1B_Channel_t *ch)
{
    e1b_acq_free_grid(ch);
    size_t total_elems = (size_t)E1B_DOPPLER_SPREAD_BINS * ch->code_sp;
    ch->acq.sum_grid = (float *)calloc(total_elems, sizeof(float));
    if (!ch->acq.sum_grid) { e1b_channel_idle_start(ch); return; }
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
    const double step_hz = 2.0 * E1B_DOPPLER_SPREAD_HZ / E1B_DOPPLER_SPREAD_BINS;
    const int two_sp = 2 * ch->code_sp;

    for (int b = 0; b < E1B_DOPPLER_SPREAD_BINS; b++)
    {
        double doppler_hz = -E1B_DOPPLER_SPREAD_HZ + b * step_hz;
        memset(ch->acq.mix, 0, (size_t)ch->acq.n_fft * sizeof(Complex_f_t));
        memcpy(ch->acq.mix, window, (size_t)two_sp * sizeof(Complex_f_t));

        mix_carrier_quarter_sin_lut(
                ch->acq.mix,
                ch->acq.mix,
                (size_t)two_sp,
                ch->fi + doppler_hz,
                0.0,
                ch->fs );

        pffft_transform_ordered(ch->acq.fft_setup, (const float *)ch->acq.mix,
                                (float *)ch->acq.fftbuf, ch->acq.fft_work, PFFFT_FORWARD);
        for (int k = 0; k < ch->acq.n_fft; k++)
        {
            // ch->acq.fftbuf[k] = e1b_cf_mul_conj(ch->acq.fftbuf[k], ch->acq.replica_fft[k]);
            ch->acq.fftbuf[k] = ch->acq.fftbuf[k] * conjf( ch->acq.replica_fft[k] );

        }
        pffft_transform_ordered(ch->acq.fft_setup, (const float *)ch->acq.fftbuf,
                                (float *) ch->acq.mix, ch->acq.fft_work, PFFFT_BACKWARD);

        float *row = &ch->acq.sum_grid[b * ch->code_sp];

        for (int k = 0; k < ch->code_sp; k++)
        {
            row[k] += ch->acq.mix[k] * conjf( ch->acq.mix[k] );
        }
    }

    ch->acq.num_periods += 1;
    if (ch->acq.num_periods * ch->code_sec < T_ACQ)
        return;

    /* Peak over the (Doppler, code-phase) surface + total power for the C/N0. */
    int idx = 0, code_offset_idx = 0;
    double p_peak = 0.0, p_total = 0.0;
    for (int b = 0; b < E1B_DOPPLER_SPREAD_BINS; b++) {
        const float *row = &ch->acq.sum_grid[b * ch->code_sp];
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
