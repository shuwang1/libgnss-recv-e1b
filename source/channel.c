#include "channel.h"
#include "tracking.h"
#include "constants.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

/* === tuning constants (from channel.rs) === */
#define T_IDLE         3.0
#define T_IDLE_MAX     30.0
#define ACQ_FAIL_GRACE 20u
#define T_ACQ          0.01
#define B_DLL          0.5
#define DLL_DISC_GAIN_BOC 3.18
#define CN0_THRESHOLD_LOCKED 35.0

static double dll_tau(double disc_gain) { return 0.25 / (B_DLL * disc_gain); }

/* Resample the ±1 BOC replica to code_sp real samples (ZOH). */
static void resample_code(const e1b_channel_t *ch, float *out)
{
    for (int i = 0; i < ch->code_sp; i++)
        out[i] = (float)ch->sig.code[(long)i * ch->code_len / ch->code_sp];
}

/* === lifecycle === */

int e1b_channel_init(e1b_channel_t *ch, int prn, double fs, double fi,
                    bool invert_spectrum, bool verbose)
{
    memset(ch, 0, sizeof(*ch));
    if (e1b_signal_e1b_init(&ch->sig, prn) != 0)
        return -1;
    ch->prn = prn;
    ch->fc = E1B_L1_HZ;
    ch->fs = fs;
    ch->fi = fi;
    ch->invert_spectrum = invert_spectrum;
    ch->verbose = verbose;
    ch->code_sec = E1B_E1_CODE_PERIOD;
    ch->code_len = E1B_E1_CODE_LEN;
    /* Round (not truncate): fs from a "4.092M" CLI arg is 4091999.999... in
     * double, so truncation gives 16367 instead of 16368 and the period is one
     * sample short every code period (the code walks off in seconds). */
    ch->code_sp = (int)llround(fs * ch->code_sec);
    ch->tau_dll = dll_tau(DLL_DISC_GAIN_BOC);
    ch->state = E1B_ST_IDLE;
    ch->acq.n_fft = (int)e1b_next_pow2((size_t)2 * ch->code_sp);

    ch->acq.fft_setup = pffft_new_setup(ch->acq.n_fft, PFFFT_COMPLEX);
    ch->acq.fft_work  = (float *)pffft_aligned_malloc((size_t)2 * ch->acq.n_fft * sizeof(float));
    if (!ch->acq.fft_setup || !ch->acq.fft_work)
        goto fail;

    /* Acquisition replica: resampled ±1 code, zero-padded, forward FFT. */
    ch->acq.replica_fft = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(e1b_cf_t));
    e1b_cf_t *rc = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(e1b_cf_t));
    if (!ch->acq.replica_fft || !rc) { pffft_aligned_free(rc); goto fail; }
    memset(rc, 0, (size_t)ch->acq.n_fft * sizeof(e1b_cf_t));
    for (int i = 0; i < ch->code_sp; i++)
        rc[i] = e1b_cf((float)ch->sig.code[(long)i * ch->code_len / ch->code_sp], 0.0f);
    pffft_transform_ordered(ch->acq.fft_setup, (const float *)rc,
                            (float *)ch->acq.replica_fft, ch->acq.fft_work, PFFFT_FORWARD);
    pffft_aligned_free(rc);

    ch->acq.mix    = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(e1b_cf_t));
    ch->acq.fftbuf = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(e1b_cf_t));
    ch->trk.prn_code = (float *)malloc((size_t)ch->code_sp * sizeof(float));
    ch->trk.scratch  = (e1b_cf_t *)malloc((size_t)ch->code_sp * sizeof(e1b_cf_t));
    if (!ch->acq.mix || !ch->acq.fftbuf || !ch->trk.prn_code || !ch->trk.scratch)
        goto fail;
    resample_code(ch, ch->trk.prn_code);

    e1b_inav_init(&ch->nav, prn);
    ch->state = E1B_ST_IDLE;
    ch->wants_acq = true;
    return 0;

fail:
    e1b_channel_free(ch);
    return -1;
}

static void acq_free_grid(e1b_channel_t *ch)
{
    if (ch->acq.sum_p) {
        for (int i = 0; i < E1B_DOPPLER_SPREAD_BINS; i++)
            free(ch->acq.sum_p[i]);
        free(ch->acq.sum_p);
        ch->acq.sum_p = NULL;
    }
}

void e1b_channel_free(e1b_channel_t *ch)
{
    acq_free_grid(ch);
    pffft_aligned_free(ch->acq.replica_fft);  ch->acq.replica_fft = NULL;
    pffft_aligned_free(ch->acq.mix);          ch->acq.mix = NULL;
    pffft_aligned_free(ch->acq.fftbuf);       ch->acq.fftbuf = NULL;
    free(ch->trk.prn_code);                   ch->trk.prn_code = NULL;
    free(ch->trk.scratch);                    ch->trk.scratch = NULL;
    pffft_aligned_free(ch->acq.fft_work);     ch->acq.fft_work = NULL;
    if (ch->acq.fft_setup) { pffft_destroy_setup(ch->acq.fft_setup); ch->acq.fft_setup = NULL; }
}

/* === state queries === */

bool e1b_channel_is_tracking(const e1b_channel_t *ch) { return ch->state == E1B_ST_TRACK; }
bool e1b_channel_is_acquiring(const e1b_channel_t *ch) { return ch->state == E1B_ST_ACQ; }
bool e1b_channel_wants_acq(const e1b_channel_t *ch)
{
    return ch->wants_acq && ch->state == E1B_ST_IDLE;
}
bool e1b_channel_ephemeris_complete(const e1b_channel_t *ch)
{
    return e1b_ephemeris_is_valid(&ch->nav.eph);
}

/* === state transitions === */

void e1b_channel_idle_start(e1b_channel_t *ch)
{
    if (ch->state == E1B_ST_TRACK && ch->verbose)
        LOG_W("E%02d: LOST cn0=%.1f ts=%.3f", ch->prn, ch->trk.cn0, ch->ts_sec);
    acq_free_grid(ch);
    ch->state = E1B_ST_IDLE;
    ch->num_idl_periods = 0;
    ch->trk.num_periods = 0;
    ch->acq.num_periods = 0;
}

static void tracking_start(e1b_channel_t *ch, double doppler_hz, double cn0,
                           double code_off_sec, int code_offset_idx)
{
    if (ch->verbose)
        LOG_I("E%02d: LOCK cn0=%.1f dopp=%5.0f code_off=%4d ts=%.3f",
              ch->prn, cn0, doppler_hz, code_offset_idx, ch->ts_sec);
    e1b_tracking_init(ch);
    ch->state = E1B_ST_TRACK;
    ch->acq.num_fails = 0;
    ch->locks += 1;
    ch->trk_streak = 0;
    if (ch->first_lock_ts == 0.0) ch->first_lock_ts = ch->ts_sec;
    ch->trk.code_off_sec = code_off_sec;
    ch->trk.doppler_hz = doppler_hz;
    ch->trk.cn0 = cn0;
}

/* === acquisition === */

static void acquisition_start(e1b_channel_t *ch)
{
    acq_free_grid(ch);
    ch->acq.sum_p = (float **)calloc(E1B_DOPPLER_SPREAD_BINS, sizeof(float *));
    if (!ch->acq.sum_p) { e1b_channel_idle_start(ch); return; }
    for (int i = 0; i < E1B_DOPPLER_SPREAD_BINS; i++) {
        ch->acq.sum_p[i] = (float *)calloc((size_t)ch->code_sp, sizeof(float));
        if (!ch->acq.sum_p[i]) { acq_free_grid(ch); e1b_channel_idle_start(ch); return; }
    }
    ch->acq.num_periods = 0;
    ch->num_idl_periods = 0;
    ch->trk.num_periods = 0;
    ch->state = E1B_ST_ACQ;
}

static void acquisition_process(e1b_channel_t *ch, const e1b_cf_t *window)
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
        acq_free_grid(ch);
        tracking_start(ch, doppler_hz, cn0, code_off_sec, code_offset_idx);
    } else {
        if (ch->acq.num_fails < 0xffffffffu) ch->acq.num_fails++;
        e1b_channel_idle_start(ch);
    }
}

/* === idle === */

static void idle_process(e1b_channel_t *ch)
{
    ch->num_idl_periods += 1;
    double idle = (ch->acq.num_fails <= ACQ_FAIL_GRACE)
        ? T_IDLE
        : fmin(T_IDLE * (ch->acq.num_fails - ACQ_FAIL_GRACE + 1), T_IDLE_MAX);
    if (ch->num_idl_periods * ch->code_sec > idle)
        ch->wants_acq = true;
}

void e1b_channel_admit_acquisition(e1b_channel_t *ch)
{
    ch->wants_acq = false;
    acquisition_start(ch);
}

/* === top-level dispatch === */

void e1b_channel_process(e1b_channel_t *ch, const e1b_cf_t *window, double ts_sec)
{
    ch->ts_sec = ts_sec;
    logger_set_sim_time(ts_sec);
    switch (ch->state) {
    case E1B_ST_ACQ:   acquisition_process(ch, window); break;
    case E1B_ST_TRACK: e1b_tracking_process(ch, window); break;
    case E1B_ST_IDLE:  idle_process(ch); break;
    }
}
