#include "channel.h"
#include "constants.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

/* === tuning constants (from channel.rs) === */
#define SP_CORR        0.5
#define NEUTRAL_CORR   40.0
#define T_IDLE         3.0
#define T_IDLE_MAX     30.0
#define ACQ_FAIL_GRACE 20u
#define T_ACQ          0.01
#define T_FPULLIN      1.0
#define T_NPULLIN      1.5
#define HALF_RATE_WINDOW 3.0
#define T_DLL          0.01
#define T_CN0          1.0
#define CN0_MEAN_ALPHA 0.2
#define B_FLL_WIDE     10.0
#define B_FLL_NARROW   2.0
#define B_PLL          10.0
#define B_DLL          0.5
#define DLL_DISC_GAIN_BOC 3.18
#define CN0_THRESHOLD_LOCKED 35.0
#define CN0_THRESHOLD_LOST   29.0

static double dll_tau(double disc_gain) { return 0.25 / (B_DLL * disc_gain); }

static double cd_norm(e1b_cd_t c) { return sqrt(c.re * c.re + c.im * c.im); }
static double cd_norm_sqr(e1b_cd_t c) { return c.re * c.re + c.im * c.im; }

/* Resample the ±1 BOC replica to code_sp real samples (ZOH). */
static void resample_code(const e1b_channel_t *ch, float *out)
{
    for (int i = 0; i < ch->code_sp; i++)
        out[i] = (float)ch->sig.code[(long)i * ch->code_len / ch->code_sp];
}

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
    ch->code_len = E1B_E1_CODE_LEN;                    /* 8184 BOC sub-chips */
    /* Round (not truncate): fs from a "4.092M" CLI arg is 4091999.999... in
     * double, so truncation gives 16367 instead of 16368 and the period is one
     * sample short every code period (the code walks off in seconds). The
     * sub-sample residual for a genuinely non-integer fs is absorbed by the DLL
     * rate-trim integrator. */
    ch->code_sp = (int)llround(fs * ch->code_sec);
    ch->tau_dll = dll_tau(DLL_DISC_GAIN_BOC);
    ch->state = E1B_ST_IDLE;
    ch->acq_n = (int)e1b_next_pow2((size_t)2 * ch->code_sp);

    ch->fft_setup = pffft_new_setup(ch->acq_n, PFFFT_COMPLEX);
    ch->fft_work  = (float *)pffft_aligned_malloc((size_t)2 * ch->acq_n * sizeof(float));
    if (!ch->fft_setup || !ch->fft_work)
        return -1;

    /* Acquisition replica: resampled ±1 code, zero-padded to acq_n, forward FFT. */
    ch->replica_fft = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq_n * sizeof(e1b_cf_t));
    e1b_cf_t *rc = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq_n * sizeof(e1b_cf_t));
    if (!ch->replica_fft || !rc) { pffft_aligned_free(rc); return -1; }
    memset(rc, 0, (size_t)ch->acq_n * sizeof(e1b_cf_t));
    for (int i = 0; i < ch->code_sp; i++)
        rc[i] = e1b_cf((float)ch->sig.code[(long)i * ch->code_len / ch->code_sp], 0.0f);
    pffft_transform_ordered(ch->fft_setup, (const float *)rc, (float *)ch->replica_fft,
                            ch->fft_work, PFFFT_FORWARD);
    pffft_aligned_free(rc);

    ch->acq_mix    = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq_n * sizeof(e1b_cf_t));
    ch->acq_fftbuf = (e1b_cf_t *)pffft_aligned_malloc((size_t)ch->acq_n * sizeof(e1b_cf_t));
    ch->prn_code   = (float *)malloc((size_t)ch->code_sp * sizeof(float));
    ch->scratch    = (e1b_cf_t *)malloc((size_t)ch->code_sp * sizeof(e1b_cf_t));
    if (!ch->acq_mix || !ch->acq_fftbuf || !ch->prn_code || !ch->scratch)
        return -1;
    resample_code(ch, ch->prn_code);

    e1b_inav_init(&ch->nav, prn);
    ch->state = E1B_ST_IDLE;
    ch->wants_acq = true;   /* born idle, wanting to search */
    return 0;
}

static void acq_free_grid(e1b_channel_t *ch)
{
    if (ch->sum_p) {
        for (int i = 0; i < E1B_DOPPLER_SPREAD_BINS; i++)
            free(ch->sum_p[i]);
        free(ch->sum_p);
        ch->sum_p = NULL;
    }
}

void e1b_channel_free(e1b_channel_t *ch)
{
    acq_free_grid(ch);
    pffft_aligned_free(ch->replica_fft);
    pffft_aligned_free(ch->acq_mix);
    pffft_aligned_free(ch->acq_fftbuf);
    free(ch->prn_code);
    free(ch->scratch);
    pffft_aligned_free(ch->fft_work);
    ch->fft_work = NULL;
    /* pffft_destroy_setup dereferences its argument — guard the failed-init path. */
    if (ch->fft_setup) { pffft_destroy_setup(ch->fft_setup); ch->fft_setup = NULL; }
}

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

/* === prompt ring === */
static void prompt_push(e1b_channel_t *ch, e1b_cd_t v)
{
    if (ch->prompt_count == E1B_PROMPT_RING) {
        memmove(&ch->prompt[0], &ch->prompt[1], (E1B_PROMPT_RING - 1) * sizeof(e1b_cd_t));
        ch->prompt_count--;
    }
    ch->prompt[ch->prompt_count++] = v;
}
static e1b_cd_t prompt_back(const e1b_channel_t *ch) { return ch->prompt[ch->prompt_count - 1]; }
static e1b_cd_t prompt_from_back(const e1b_channel_t *ch, int k) { return ch->prompt[ch->prompt_count - 1 - k]; }

/* === state transitions === */
static void idle_start(e1b_channel_t *ch)
{
    if (ch->state == E1B_ST_TRACK && ch->verbose)
        LOG_W("E%02d: LOST cn0=%.1f ts=%.3f", ch->prn, ch->cn0, ch->ts_sec);
    acq_free_grid(ch);
    ch->state = E1B_ST_IDLE;
    ch->num_idl_periods = 0;
    ch->num_trk_periods = 0;
    ch->num_acq_periods = 0;
}

static void tracking_init(e1b_channel_t *ch)
{
    ch->doppler_hz = 0.0;
    ch->cn0 = 0.0;
    ch->accum_doppler_cyc = 0.0;
    ch->code_off_sec = 0.0;
    /* code_rate_trim deliberately survives re-locks (front-end skew constant). */
    ch->disc_saturated_streak = 0;
    ch->err_phase = 0.0;
    ch->sum_corr_p = ch->sum_corr_e = ch->sum_corr_l = ch->sum_corr_noise = 0.0;
    ch->tx_phase_ref_ts = 0.0;
    ch->tx_phase_ref = 0.0;
    ch->last_code_off_samples = 0.0;
    ch->num_trk_periods = 0;
    ch->num_acq_periods = 0;
    ch->num_idl_periods = 0;
    ch->num_tx_codes = 0.0;
    ch->prompt_count = 0;
    memset(&ch->meas, 0, sizeof(ch->meas));
    e1b_inav_reset(&ch->nav);
}

static void tracking_start(e1b_channel_t *ch, double doppler_hz, double cn0,
                           double code_off_sec, int code_offset_idx)
{
    if (ch->verbose)
        LOG_I("E%02d: LOCK cn0=%.1f dopp=%5.0f code_off=%4d ts=%.3f",
              ch->prn, cn0, doppler_hz, code_offset_idx, ch->ts_sec);
    tracking_init(ch);
    ch->state = E1B_ST_TRACK;
    ch->num_acq_fails = 0;
    ch->locks += 1;
    ch->trk_streak = 0;
    if (ch->first_lock_ts == 0.0) ch->first_lock_ts = ch->ts_sec;
    ch->code_off_sec = code_off_sec;
    ch->doppler_hz = doppler_hz;
    ch->cn0 = cn0;
}

/* === acquisition === */
static void acquisition_start(e1b_channel_t *ch)
{
    acq_free_grid(ch);
    ch->sum_p = (float **)calloc(E1B_DOPPLER_SPREAD_BINS, sizeof(float *));
    for (int i = 0; i < E1B_DOPPLER_SPREAD_BINS; i++)
        ch->sum_p[i] = (float *)calloc((size_t)ch->code_sp, sizeof(float));
    ch->num_acq_periods = 0;
    ch->num_idl_periods = 0;
    ch->num_trk_periods = 0;
    ch->state = E1B_ST_ACQ;
}

static void acquisition_process(e1b_channel_t *ch, const e1b_cf_t *window)
{
    const double step_hz = 2.0 * E1B_DOPPLER_SPREAD_HZ / E1B_DOPPLER_SPREAD_BINS;
    const int two_sp = 2 * ch->code_sp;

    for (int b = 0; b < E1B_DOPPLER_SPREAD_BINS; b++) {
        double doppler_hz = -E1B_DOPPLER_SPREAD_HZ + b * step_hz;
        memset(ch->acq_mix, 0, (size_t)ch->acq_n * sizeof(e1b_cf_t));
        memcpy(ch->acq_mix, window, (size_t)two_sp * sizeof(e1b_cf_t));
        e1b_doppler_shift(ch->acq_mix, two_sp, ch->fi + doppler_hz, 0.0, ch->fs);
        pffft_transform_ordered(ch->fft_setup, (const float *)ch->acq_mix,
                                (float *)ch->acq_fftbuf, ch->fft_work, PFFFT_FORWARD);
        for (int k = 0; k < ch->acq_n; k++)
            ch->acq_fftbuf[k] = e1b_cf_mul_conj(ch->acq_fftbuf[k], ch->replica_fft[k]);
        /* Unnormalized inverse (PFFFT_BACKWARD(PFFFT_FORWARD(x)) = N*x); the
         * C/N0 below is a ratio, so the common N factor cancels. */
        pffft_transform_ordered(ch->fft_setup, (const float *)ch->acq_fftbuf,
                                (float *)ch->acq_mix, ch->fft_work, PFFFT_BACKWARD);
        float *row = ch->sum_p[b];
        for (int k = 0; k < ch->code_sp; k++)
            row[k] += e1b_cf_norm_sqr(ch->acq_mix[k]);
    }

    ch->num_acq_periods += 1;
    if (ch->num_acq_periods * ch->code_sec < T_ACQ)
        return;

    /* Peak over the (Doppler, code-phase) surface + total power for the C/N0. */
    int idx = 0, code_offset_idx = 0;
    double p_peak = 0.0, p_total = 0.0;
    for (int b = 0; b < E1B_DOPPLER_SPREAD_BINS; b++) {
        const float *row = ch->sum_p[b];
        size_t j; float v;
        e1b_max_with_idx(row, (size_t)ch->code_sp, &j, &v);
        if (v > p_peak) { idx = b; p_peak = v; code_offset_idx = (int)j; }
        for (int k = 0; k < ch->code_sp; k++) p_total += row[k];
    }
    double doppler_hz = -E1B_DOPPLER_SPREAD_HZ + idx * step_hz;
    double code_off_sec = (double)code_offset_idx / ch->code_sp * ch->code_sec;
    double p_avg = p_total / ch->code_sp / E1B_DOPPLER_SPREAD_BINS;
    double cn0 = 10.0 * log10((p_peak - p_avg) / p_avg / ch->code_sec);
    ch->acq_cn0 = cn0;

    if (cn0 >= CN0_THRESHOLD_LOCKED) {
        acq_free_grid(ch);
        tracking_start(ch, doppler_hz, cn0, code_off_sec, code_offset_idx);
    } else {
        if (ch->num_acq_fails < 0xffffffffu) ch->num_acq_fails++;
        idle_start(ch);
    }
}

static void idle_process(e1b_channel_t *ch)
{
    ch->num_idl_periods += 1;
    double idle = (ch->num_acq_fails <= ACQ_FAIL_GRACE)
        ? T_IDLE
        : fmin(T_IDLE * (ch->num_acq_fails - ACQ_FAIL_GRACE + 1), T_IDLE_MAX);
    /* Ready to search — but don't self-promote: flag it and let the receiver
     * admit up to the concurrency cap (channel.rs admit_acquisition). */
    if (ch->num_idl_periods * ch->code_sec > idle)
        ch->wants_acq = true;
}

void e1b_channel_admit_acquisition(e1b_channel_t *ch)
{
    ch->wants_acq = false;
    acquisition_start(ch);
}

/* === tracking === */
static double trk_elapsed(const e1b_channel_t *ch)
{
    return ch->num_trk_periods * ch->code_sec;
}

/* Fused E/P/L/noise correlation (channel.rs correlate). */
static void correlate(const e1b_cf_t *sig, const float *code, int len,
                      int pos, int pos_noise,
                      e1b_cd_t *p, e1b_cd_t *e, e1b_cd_t *l, e1b_cd_t *nz)
{
    e1b_cd_t P = {0,0}, E = {0,0}, L = {0,0}, N = {0,0};
    for (int j = 0; j < len; j++) {
        float sr = sig[j].re, si = sig[j].im, cj = code[j];
        P.re += sr * cj; P.im += si * cj;
        if (j + pos < len) {
            float ce = code[j + pos];
            E.re += sr * ce; E.im += si * ce;
            L.re += sig[j + pos].re * cj; L.im += sig[j + pos].im * cj;
        }
        if (j + pos_noise < len) {
            float cn = code[j + pos_noise];
            N.re += sr * cn; N.im += si * cn;
        }
    }
    P.re /= len; P.im /= len;
    E.re /= (len - pos); E.im /= (len - pos);
    L.re /= (len - pos); L.im /= (len - pos);
    N.re /= (len - pos_noise); N.im /= (len - pos_noise);
    *p = P; *e = E; *l = L; *nz = N;
}

static void advance_code_and_carrier_phase(e1b_channel_t *ch)
{
    double tau = ch->code_sec;
    double fc_cur = ch->fi + ch->doppler_hz;
    ch->accum_doppler_cyc += ch->doppler_hz * tau;
    double aid = ch->invert_spectrum ? -1.0 : 1.0;
    ch->code_off_sec -= aid * ch->doppler_hz / ch->fc * tau;

    if (ch->code_off_sec >= ch->code_sec) {
        ch->code_off_sec -= ch->code_sec;
        ch->num_tx_codes += 1.0;
        if (ch->prompt_count > 0) { ch->prompt_count--; ch->num_trk_periods--; }
    } else if (ch->code_off_sec < 0.0) {
        ch->code_off_sec += ch->code_sec;
        ch->num_tx_codes -= 1.0;
        if (ch->prompt_count > 0) { prompt_push(ch, prompt_back(ch)); ch->num_trk_periods++; }
    }

    double code_off = ch->code_off_sec * ch->fs;
    ch->phi = ch->fi * tau + ch->accum_doppler_cyc + fc_cur * ch->code_off_sec;
    ch->last_code_off_samples = code_off;
}

static void tracking_compute_correlation(e1b_channel_t *ch, const e1b_cf_t *window,
                                         e1b_cd_t *p, e1b_cd_t *e, e1b_cd_t *l, e1b_cd_t *nz)
{
    int n = ch->code_sp;
    int code_idx = (int)ch->last_code_off_samples;   /* trunc toward zero */
    int lo = code_idx >= 0 ? code_idx : n + code_idx;
    if (lo < 0) lo = 0;
    if (lo + n > 2 * n) lo = 2 * n - n; /* clamp within the 2-period window */

    memcpy(ch->scratch, window + lo, (size_t)n * sizeof(e1b_cf_t));
    e1b_doppler_shift(ch->scratch, n, ch->fi + ch->doppler_hz, ch->phi, ch->fs);

    double sp_per_chip = ch->code_sec * ch->fs / ch->code_len;
    int pos = (int)(SP_CORR * sp_per_chip);
    int pos_noise = (int)(NEUTRAL_CORR * sp_per_chip);
    if (pos < 1) pos = 1;
    if (pos_noise >= n) pos_noise = n - 1;
    correlate(ch->scratch, ch->prn_code, n, pos, pos_noise, p, e, l, nz);
}

static void run_fll(e1b_channel_t *ch)
{
    if (ch->num_trk_periods < 2) return;
    e1b_cd_t c1 = prompt_from_back(ch, 0);
    e1b_cd_t c2 = prompt_from_back(ch, 1);
    double dot = c1.re * c2.re + c1.im * c2.im;
    double cross = c1.re * c2.im - c1.im * c2.re;
    if (dot == 0.0) return;
    double b = trk_elapsed(ch) < T_FPULLIN / 2.0 ? B_FLL_WIDE : B_FLL_NARROW;
    double err_freq = atan(cross / dot) / 2.0 / M_PI;
    ch->doppler_hz -= b / 0.25 * err_freq;
}

static void run_pll(e1b_channel_t *ch, e1b_cd_t p)
{
    if (p.re == 0.0) return;
    double err_phase = atan(p.im / p.re) / 2.0 / M_PI;
    double w = B_PLL / 0.53;
    ch->doppler_hz += 1.4 * w * (err_phase - ch->err_phase) + w * w * err_phase * ch->code_sec;
    ch->err_phase = err_phase;
}

static void run_dll(e1b_channel_t *ch, e1b_cd_t e, e1b_cd_t l)
{
    int n = (int)(T_DLL / ch->code_sec);
    if (n < 1) n = 1;
    ch->sum_corr_e += cd_norm(e);
    ch->sum_corr_l += cd_norm(l);
    if (ch->num_trk_periods % n != 0) return;

    double ee = ch->sum_corr_e, ll = ch->sum_corr_l;
    double disc = (ee - ll) / (ee + ll);
    double err_code = disc / 2.0 * ch->code_sec / ch->code_len;
    double t_u = ch->code_sec * n;

    ch->disc_saturated_streak = (fabs(disc) > 0.5) ? ch->disc_saturated_streak + 1 : 0;
    bool pull_in = ch->disc_saturated_streak >= 3;
    double gain = pull_in ? 0.5 * ch->tau_dll / t_u : B_DLL / 0.25;

    double dclamp = disc < -0.3 ? -0.3 : (disc > 0.3 ? 0.3 : disc);
    double err_learn = dclamp / 2.0 * ch->code_sec / ch->code_len;
    if (trk_elapsed(ch) > T_FPULLIN)
        ch->code_rate_trim -= 0.25 * B_DLL / ch->tau_dll * err_learn * t_u;
    ch->code_off_sec += ch->code_rate_trim * t_u;
    ch->code_off_sec -= gain * err_code * t_u;
    ch->sum_corr_e = 0.0;
    ch->sum_corr_l = 0.0;
}

static void update_cn0(e1b_channel_t *ch, e1b_cd_t p, e1b_cd_t nz)
{
    ch->sum_corr_p += cd_norm_sqr(p);
    ch->sum_corr_noise += cd_norm_sqr(nz);
    int n = (int)(T_CN0 / ch->code_sec);
    if (n < 1) n = 1;
    if (ch->num_trk_periods % n != 0) return;
    if (ch->sum_corr_noise > 0.0) {
        double cn0 = 10.0 * log10(ch->sum_corr_p / ch->sum_corr_noise / ch->code_sec);
        ch->cn0 += 0.5 * (cn0 - ch->cn0);
        if (ch->mean_cn0 == 0.0) ch->mean_cn0 = ch->cn0;
        else ch->mean_cn0 += CN0_MEAN_ALPHA * (ch->cn0 - ch->mean_cn0);
    }
    ch->sum_corr_noise = 0.0;
    ch->sum_corr_p = 0.0;
}

/* Galileo half-symbol-rate Costas false-lock monitor (channel.rs). */
static void monitor_code_carrier_consistency(e1b_channel_t *ch)
{
    double tx_phase = trk_elapsed(ch) - ch->code_off_sec;
    if (ch->tx_phase_ref == 0.0) {
        if (trk_elapsed(ch) > T_FPULLIN + 4.0) {
            ch->tx_phase_ref_ts = ch->ts_sec;
            ch->tx_phase_ref = tx_phase;
        }
        return;
    }
    double dt = ch->ts_sec - ch->tx_phase_ref_ts;
    if (dt < HALF_RATE_WINDOW) return;
    double code_dopp = ((tx_phase - ch->tx_phase_ref) / dt - 1.0) * ch->fc;
    double phys_dopp = ch->invert_spectrum ? -ch->doppler_hz : ch->doppler_hz;
    double div = code_dopp - phys_dopp;
    double stephz = 1.0 / (2.0 * ch->code_sec);   /* 125 Hz for E1-B */
    double k = round(div / stephz);
    if (fabs(k) == 1.0) {
        ch->doppler_hz += k * stephz;
        ch->err_phase = 0.0;
        if (ch->verbose)
            LOG_W("E%02d: half-rate false lock corrected %+.0f Hz -> %.0f Hz ts=%.1f",
                  ch->prn, k * stephz, ch->doppler_hz, ch->ts_sec);
    }
    ch->tx_phase_ref_ts = ch->ts_sec;
    ch->tx_phase_ref = tx_phase;
}

static void tracking_process(e1b_channel_t *ch, const e1b_cf_t *window)
{
    advance_code_and_carrier_phase(ch);
    e1b_cd_t p, e, l, nz;
    tracking_compute_correlation(ch, window, &p, &e, &l, &nz);

    prompt_push(ch, p);
    ch->num_trk_periods += 1;
    ch->num_tx_codes += 1.0;
    ch->trk_periods += 1;
    ch->trk_streak += 1;
    if (ch->trk_streak > ch->max_trk_streak) ch->max_trk_streak = ch->trk_streak;
    if (ch->cn0 > ch->peak_cn0) ch->peak_cn0 = ch->cn0;

    ch->meas.trk_phase = trk_elapsed(ch);
    ch->meas.ts_sec = ch->ts_sec;
    ch->meas.code_off_sec = ch->code_off_sec;
    ch->meas.carrier_cyc = ch->accum_doppler_cyc;
    ch->meas.lock_id = ch->locks;
    ch->meas.carrier_hz = ch->fc;
    ch->meas.doppler_hz = ch->doppler_hz;

    if (trk_elapsed(ch) < T_FPULLIN)
        run_fll(ch);
    else
        run_pll(ch, p);

    run_dll(ch, e, l);
    update_cn0(ch, p, nz);

    if (trk_elapsed(ch) >= T_NPULLIN)
        e1b_inav_feed(&ch->nav, p.re, ch->ts_sec, ch->meas.trk_phase);

    monitor_code_carrier_consistency(ch);
    ch->meas.cn0 = ch->cn0;

    if (ch->verbose && ch->num_trk_periods % 250 == 0)
        LOG_I("E%02d: TRCK ts=%.2f cn0=%.1f dopp=%.1f code_off_us=%.3f trim_ns=%.2f words=%lu",
              ch->prn, ch->ts_sec, ch->cn0, ch->doppler_hz,
              ch->code_off_sec * 1e6, ch->code_rate_trim * 1e9, ch->nav.words_ok);

    if (ch->cn0 < CN0_THRESHOLD_LOST)
        idle_start(ch);
}

void e1b_channel_process(e1b_channel_t *ch, const e1b_cf_t *window, double ts_sec)
{
    ch->ts_sec = ts_sec;
    logger_set_sim_time(ts_sec);
    switch (ch->state) {
    case E1B_ST_ACQ:   acquisition_process(ch, window); break;
    case E1B_ST_TRACK: tracking_process(ch, window); break;
    case E1B_ST_IDLE:  idle_process(ch); break;
    }
}
