/*
 * tracking.c — Galileo E1-B tracking loops.
 *
 * FLL/PLL carrier tracking, DLL code tracking with PI rate-trim integrator,
 * CN0 estimation, and the Galileo half-symbol-rate Costas false-lock monitor.
 * Extracted from channel.c; operates on ch->trk.* sub-state.
 */
#include "tracking.h"
#include "constants.h"
#include "logger.h"
#include "mixers.h"

#include <string.h>
#include <math.h>

/* === tuning constants (from channel.rs) === */
#define SP_CORR        0.5
#define NEUTRAL_CORR   40.0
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
#define CN0_THRESHOLD_LOST   29.0

static inline double cd_norm(Complex_t c) { return cabs(c); }
static inline double cd_norm_sqr(Complex_t c) { return creal(c) * creal(c) + cimag(c) * cimag(c); }

static double trk_elapsed(const E1B_Channel_t *ch)
{
    return ch->trk.num_periods * ch->code_sec;
}

/* === prompt ring === */
static void prompt_push(E1B_Channel_t *ch, Complex_t v)
{
    if (ch->trk.prompt_count == E1B_PROMPT_RING) {
        memmove(&ch->trk.prompt[0], &ch->trk.prompt[1],
                (E1B_PROMPT_RING - 1) * sizeof(Complex_t));
        ch->trk.prompt_count--;
    }
    ch->trk.prompt[ch->trk.prompt_count++] = v;
}
static Complex_t prompt_back(const E1B_Channel_t *ch)
{
    return ch->trk.prompt[ch->trk.prompt_count - 1];
}
static Complex_t prompt_from_back(const E1B_Channel_t *ch, int k)
{
    return ch->trk.prompt[ch->trk.prompt_count - 1 - k];
}

/* === public entry points === */

void e1b_tracking_init(E1B_Channel_t *ch)
{
    ch->trk.doppler_hz = 0.0;
    ch->trk.cn0 = 0.0;
    ch->trk.accum_doppler_cyc = 0.0;
    ch->trk.code_off_sec = 0.0;
    /* code_rate_trim deliberately survives re-locks (front-end skew constant). */
    ch->trk.disc_saturated_streak = 0;
    ch->trk.err_phase = 0.0;
    ch->trk.sum_corr_p = ch->trk.sum_corr_e = ch->trk.sum_corr_l = ch->trk.sum_corr_noise = 0.0;
    ch->trk.tx_phase_ref_ts = 0.0;
    ch->trk.tx_phase_ref = 0.0;
    ch->trk.last_code_off_samples = 0.0;
    ch->trk.num_periods = 0;
    ch->trk.num_tx_codes = 0.0;
    ch->trk.prompt_count = 0;
    memset(&ch->meas, 0, sizeof(ch->meas));
    e1b_inav_reset(&ch->nav);
}

/* Fused E/P/L/noise correlation with explicit SIMD vectorization pragmas. */
static void correlate(const Complex_f_t * restrict sig, const float * restrict code, int len,
                      int pos, int pos_noise,
                      Complex_t *p, Complex_t *e, Complex_t *l, Complex_t *nz)
{
    float Pre = 0.0f, Pim = 0.0f, Ere = 0.0f, Eim = 0.0f;
    float Lre = 0.0f, Lim = 0.0f, Nre = 0.0f, Nim = 0.0f;
    int len_pos = len - pos;
    int len_nz  = len - pos_noise;

    /* Vectorized main loop for prompt P */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC ivdep
#elif defined(__clang__)
#pragma clang loop vectorize(enable) interleave(enable)
#endif
#if defined(_OPENMP)
#pragma omp simd
#endif
    for (int j = 0; j < len; j++) {
        float sr = crealf(sig[j]), si = cimagf(sig[j]), cj = code[j];
        Pre += sr * cj;
        Pim += si * cj;
    }

    /* Vectorized early and late correlation */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC ivdep
#elif defined(__clang__)
#pragma clang loop vectorize(enable) interleave(enable)
#endif
#if defined(_OPENMP)
#pragma omp simd
#endif
    for (int j = 0; j < len_pos; j++) {
        float sr = crealf(sig[j]), si = cimagf(sig[j]);
        float ce = code[j + pos];
        float cj = code[j];
        Ere += sr * ce;
        Eim += si * ce;
        Lre += crealf(sig[j + pos]) * cj;
        Lim += cimagf(sig[j + pos]) * cj;
    }

    /* Vectorized noise correlation */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC ivdep
#elif defined(__clang__)
#pragma clang loop vectorize(enable) interleave(enable)
#endif
#if defined(_OPENMP)
#pragma omp simd
#endif
    for (int j = 0; j < len_nz; j++) {
        float sr = crealf(sig[j]), si = cimagf(sig[j]);
        float cn = code[j + pos_noise];
        Nre += sr * cn;
        Nim += si * cn;
    }

    float inv_len = 1.0f / (float)len;
    float inv_pos = 1.0f / (float)len_pos;
    float inv_nz  = 1.0f / (float)len_nz;

    *p   = (Pre * inv_len) + (Pim * inv_len) * I;
    *e   = (Ere * inv_pos) + (Eim * inv_pos) * I;
    *l   = (Lre * inv_pos) + (Lim * inv_pos) * I;
    *nz  = (Nre * inv_nz)  + (Nim * inv_nz)  * I;
}

static void advance_code_and_carrier_phase(E1B_Channel_t *ch)
{
    double tau = ch->code_sec;
    double fc_cur = ch->fi + ch->trk.doppler_hz;
    ch->trk.accum_doppler_cyc += ch->trk.doppler_hz * tau;
    double aid = ch->invert_spectrum ? -1.0 : 1.0;
    ch->trk.code_off_sec -= aid * ch->trk.doppler_hz / ch->fc * tau;

    if (ch->trk.code_off_sec >= ch->code_sec) {
        ch->trk.code_off_sec -= ch->code_sec;
        ch->trk.num_tx_codes += 1.0;
        if (ch->trk.prompt_count > 0) { ch->trk.prompt_count--; ch->trk.num_periods--; }
    } else if (ch->trk.code_off_sec < 0.0) {
        ch->trk.code_off_sec += ch->code_sec;
        ch->trk.num_tx_codes -= 1.0;
        if (ch->trk.prompt_count > 0) { prompt_push(ch, prompt_back(ch)); ch->trk.num_periods++; }
    }

    double code_off = ch->trk.code_off_sec * ch->fs;
    ch->trk.phi = ch->fi * tau + ch->trk.accum_doppler_cyc + fc_cur * ch->trk.code_off_sec;
    ch->trk.last_code_off_samples = code_off;
}

static void tracking_compute_correlation(E1B_Channel_t *ch, const Complex_f_t *window,
                                         Complex_t *p, Complex_t *e, Complex_t *l, Complex_t *nz)
{
    int n = ch->code_sp;
    int code_idx = (int)ch->trk.last_code_off_samples;
    int lo = code_idx >= 0 ? code_idx : n + code_idx;
    if (lo < 0) lo = 0;
    if (lo + n > 2 * n) lo = 2 * n - n;

    /* Out-of-place carrier mix straight from the window (no scratch copy).
     * trk.phi is kept in cycles; the libgnss-util mixers take radians. */
    mix_carrier_quarter_sin_lut(ch->trk.scratch, window + lo, (size_t)n,
                                ch->fi + ch->trk.doppler_hz,
                                2.0 * M_PI * ch->trk.phi, ch->fs);

    double sp_per_chip = ch->code_sec * ch->fs / ch->code_len;
    int pos = (int)(SP_CORR * sp_per_chip);
    int pos_noise = (int)(NEUTRAL_CORR * sp_per_chip);
    if (pos < 1) pos = 1;
    if (pos_noise >= n) pos_noise = n - 1;
    correlate(ch->trk.scratch, ch->trk.prn_code, n, pos, pos_noise, p, e, l, nz);
}

static void run_fll(E1B_Channel_t *ch)
{
    if (ch->trk.num_periods < 2) return;
    Complex_t c1 = prompt_from_back(ch, 0);
    Complex_t c2 = prompt_from_back(ch, 1);
    double dot = creal(c1) * creal(c2) + cimag(c1) * cimag(c2);
    double cross = creal(c1) * cimag(c2) - cimag(c1) * creal(c2);
    if (dot == 0.0) return;
    double b = trk_elapsed(ch) < T_FPULLIN / 2.0 ? B_FLL_WIDE : B_FLL_NARROW;
    double err_freq = atan(cross / dot) / 2.0 / M_PI;
    ch->trk.doppler_hz -= b / 0.25 * err_freq;
}

static void run_pll(E1B_Channel_t *ch, Complex_t p)
{
    if (creal(p) == 0.0) return;
    double err_phase = atan(cimag(p) / creal(p)) / 2.0 / M_PI;
    double w = B_PLL / 0.53;
    ch->trk.doppler_hz += 1.4 * w * (err_phase - ch->trk.err_phase) + w * w * err_phase * ch->code_sec;
    ch->trk.err_phase = err_phase;
}

static void run_dll(E1B_Channel_t *ch, Complex_t e, Complex_t l)
{
    int n = (int)(T_DLL / ch->code_sec);
    if (n < 1) n = 1;
    ch->trk.sum_corr_e += cd_norm(e);
    ch->trk.sum_corr_l += cd_norm(l);
    if (ch->trk.num_periods % n != 0) return;

    double ee = ch->trk.sum_corr_e, ll = ch->trk.sum_corr_l;
    double disc = (ee - ll) / (ee + ll);
    double err_code = disc / 2.0 * ch->code_sec / ch->code_len;
    double t_u = ch->code_sec * n;

    ch->trk.disc_saturated_streak = (fabs(disc) > 0.5) ? ch->trk.disc_saturated_streak + 1 : 0;
    bool pull_in = ch->trk.disc_saturated_streak >= 3;
    double gain = pull_in ? 0.5 * ch->tau_dll / t_u : B_DLL / 0.25;

    double dclamp = disc < -0.3 ? -0.3 : (disc > 0.3 ? 0.3 : disc);
    double err_learn = dclamp / 2.0 * ch->code_sec / ch->code_len;
    if (trk_elapsed(ch) > T_FPULLIN)
        ch->trk.code_rate_trim -= 0.25 * B_DLL / ch->tau_dll * err_learn * t_u;
    ch->trk.code_off_sec += ch->trk.code_rate_trim * t_u;
    ch->trk.code_off_sec -= gain * err_code * t_u;
    ch->trk.sum_corr_e = 0.0;
    ch->trk.sum_corr_l = 0.0;
}

static void update_cn0(E1B_Channel_t *ch, Complex_t p, Complex_t nz)
{
    ch->trk.sum_corr_p += cd_norm_sqr(p);
    ch->trk.sum_corr_noise += cd_norm_sqr(nz);
    int n = (int)(T_CN0 / ch->code_sec);
    if (n < 1) n = 1;
    if (ch->trk.num_periods % n != 0) return;
    if (ch->trk.sum_corr_noise > 0.0) {
        double cn0 = 10.0 * log10(ch->trk.sum_corr_p / ch->trk.sum_corr_noise / ch->code_sec);
        ch->trk.cn0 += 0.5 * (cn0 - ch->trk.cn0);
        if (ch->mean_cn0 == 0.0) ch->mean_cn0 = ch->trk.cn0;
        else ch->mean_cn0 += CN0_MEAN_ALPHA * (ch->trk.cn0 - ch->mean_cn0);
    }
    ch->trk.sum_corr_noise = 0.0;
    ch->trk.sum_corr_p = 0.0;
}

/* Galileo half-symbol-rate Costas false-lock monitor (channel.rs). */
static void monitor_code_carrier_consistency(E1B_Channel_t *ch)
{
    double tx_phase = trk_elapsed(ch) - ch->trk.code_off_sec;
    if (ch->trk.tx_phase_ref == 0.0) {
        if (trk_elapsed(ch) > T_FPULLIN + 4.0) {
            ch->trk.tx_phase_ref_ts = ch->ts_sec;
            ch->trk.tx_phase_ref = tx_phase;
        }
        return;
    }
    double dt = ch->ts_sec - ch->trk.tx_phase_ref_ts;
    if (dt < HALF_RATE_WINDOW) return;
    double code_dopp = ((tx_phase - ch->trk.tx_phase_ref) / dt - 1.0) * ch->fc;
    double phys_dopp = ch->invert_spectrum ? -ch->trk.doppler_hz : ch->trk.doppler_hz;
    double div = code_dopp - phys_dopp;
    double stephz = 1.0 / (2.0 * ch->code_sec);   /* 125 Hz for E1-B */
    double k = round(div / stephz);
    if (fabs(k) == 1.0) {
        ch->trk.doppler_hz += k * stephz;
        ch->trk.err_phase = 0.0;
        if (ch->verbose)
            LOG_W("E%02d: half-rate false lock corrected %+.0f Hz -> %.0f Hz ts=%.1f",
                  ch->prn, k * stephz, ch->trk.doppler_hz, ch->ts_sec);
    }
    ch->trk.tx_phase_ref_ts = ch->ts_sec;
    ch->trk.tx_phase_ref = tx_phase;
}

/* Forward declaration — idle_start lives in channel.c */
extern void e1b_channel_idle_start(E1B_Channel_t *ch);

void e1b_tracking_process(E1B_Channel_t *ch, const Complex_f_t *window)
{
    advance_code_and_carrier_phase(ch);
    Complex_t p, e, l, nz;
    tracking_compute_correlation(ch, window, &p, &e, &l, &nz);

    prompt_push(ch, p);
    ch->trk.num_periods += 1;
    ch->trk.num_tx_codes += 1.0;
    ch->trk_periods += 1;
    ch->trk_streak += 1;
    if (ch->trk_streak > ch->max_trk_streak) ch->max_trk_streak = ch->trk_streak;
    if (ch->trk.cn0 > ch->peak_cn0) ch->peak_cn0 = ch->trk.cn0;

    ch->meas.trk_phase = trk_elapsed(ch);
    ch->meas.ts_sec = ch->ts_sec;
    ch->meas.code_off_sec = ch->trk.code_off_sec;
    ch->meas.carrier_cyc = ch->trk.accum_doppler_cyc;
    ch->meas.lock_id = ch->locks;
    ch->meas.carrier_hz = ch->fc;
    ch->meas.doppler_hz = ch->trk.doppler_hz;

    if (trk_elapsed(ch) < T_FPULLIN)
        run_fll(ch);
    else
        run_pll(ch, p);

    run_dll(ch, e, l);
    update_cn0(ch, p, nz);

    if (trk_elapsed(ch) >= T_NPULLIN)
        e1b_inav_feed(&ch->nav, creal(p), ch->ts_sec, ch->meas.trk_phase);

    monitor_code_carrier_consistency(ch);
    ch->meas.cn0 = ch->trk.cn0;

    if (ch->verbose && ch->trk.num_periods % 250 == 0)
        LOG_I("E%02d: TRCK ts=%.2f cn0=%.1f dopp=%.1f code_off_us=%.3f trim_ns=%.2f words=%lu",
              ch->prn, ch->ts_sec, ch->trk.cn0, ch->trk.doppler_hz,
              ch->trk.code_off_sec * 1e6, ch->trk.code_rate_trim * 1e9, ch->nav.words_ok);

    if (ch->trk.cn0 < CN0_THRESHOLD_LOST)
        e1b_channel_idle_start(ch);
}
