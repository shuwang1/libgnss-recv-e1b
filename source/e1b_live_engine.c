#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "e1b_live_engine.h"
#include "e1b_pvt_fallback.h"
#include "acquisition.h"
#include "acquisition_compute_1d.h"
#include "carrier_noise.h"
#include "channel.h"
#include "constants.h"
#include "coordinates.h"
#include "date_time.h"
#include "ephemeris.h"
#include "gnss_recv_json.h"
#include "hatch_filter.h"
#include "inav.h"
#include "ionospheric_delays.h"
#include "logger.h"
#include "mixers.h"
#include "output.h"
#include "peak_search.h"
#include "pffft.h"
#include "pvt_solver.h"
#include "range.h"
#include "receiver.h"
#include "satellite_pvt.h"
#include "signal.h"
#include "tracking.h"

#include <complex.h>
#include <math.h>
#include <pthread.h>
#if defined(__linux__)
#include </usr/include/signal.h>
#else
#include <sys/signal.h>
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#ifdef _OPENMP
#include <omp.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Strictly async-signal-safe stop latch for clean SIGINT/SIGTERM Bias-T teardown */
static volatile sig_atomic_t g_e1b_live_sig_stop = 0;

static void e1b_live_sig_handler(int sig)
{
    (void)sig;
    g_e1b_live_sig_stop = 1;
}

static double mono_now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint64_t mono_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static double current_peak_rss_mib(void)
{
#if defined(__linux__)
    FILE *fp = fopen("/proc/self/status", "r");
    if (fp) {
        char line[256];
        double mib = 0.0;
        while (fgets(line, sizeof(line), fp)) {
            unsigned long kb = 0;
            if (sscanf(line, "VmHWM: %lu kB", &kb) == 1) {
                mib = (double)kb / 1024.0;
                break;
            }
        }
        fclose(fp);
        if (mib > 0.0) return mib;
    }
#endif
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0.0;
#if defined(__APPLE__)
    return (double)ru.ru_maxrss / (1024.0 * 1024.0);
#else
    return (double)ru.ru_maxrss / 1024.0;
#endif
}

static int cmp_double_asc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da < db) ? -1 : ((da > db) ? 1 : 0);
}

/* Uncapped dynamic double vector for exact whole-run percentile statistics */
typedef struct {
    double *data;
    size_t count;
    size_t cap;
    double max_val;
    double sum;
} e1b_stat_vec_t;

static void stat_vec_init(e1b_stat_vec_t *v)
{
    memset(v, 0, sizeof(*v));
}

static void stat_vec_push(e1b_stat_vec_t *v, double val)
{
    if (!isfinite(val)) return;
    if (v->count == 0 || val > v->max_val) v->max_val = val;
    v->sum += val;
    if (v->count >= v->cap) {
        size_t new_cap = (v->cap == 0) ? 4096u : (v->cap * 2u);
        double *nb = (double *)realloc(v->data, new_cap * sizeof(double));
        if (!nb) return;
        v->data = nb;
        v->cap = new_cap;
    }
    v->data[v->count++] = val;
}

static double stat_vec_percentile(e1b_stat_vec_t *v, double pct)
{
    if (!v || v->count == 0) return 0.0;
    qsort(v->data, v->count, sizeof(double), cmp_double_asc);
    double idx_f = (pct / 100.0) * (double)(v->count - 1u);
    size_t idx = (size_t)llround(idx_f);
    if (idx >= v->count) idx = v->count - 1u;
    return v->data[idx];
}

static void stat_vec_free(e1b_stat_vec_t *v)
{
    free(v->data);
    memset(v, 0, sizeof(*v));
}

/* =========================================================================
 * Exact 2N = 20,480 Zero-Padded Shared-Forward-FFT PCPS Batch Acquisition
 *
 * Matches libgnss-util acquisition_proc_compute() conventions identically:
 *   - fftlen = 2 * code_sp (20,480 at 2.56 MS/s = 2^12 * 5, native PFFFT radix)
 *   - Right-zero-padded BOC(1,1) code replica C_p = FFT_2N(code_p)
 *   - Input period p uses 2N contiguous samples [P_p, P_{p+1}] so every lag
 *     0..N-1 sums a full N-sample code period without wrap aliasing or
 *     consecutive I/NAV data-symbol cancellation
 *   - Spectral bin spacing = fs / fftlen = 125.0 Hz exact => M=1 single
 *     forward FFT per period shared read-only across all candidate PRNs
 *   - Per-worker scratch is ~360 KiB (L2-hot row[N]), eliminating the 675 MiB
 *     per-channel 480-bin power plane allocation completely!
 * ========================================================================= */

typedef struct {
    int code_sp;         /* N = 10,240 at 2.56 MS/s */
    int fftlen;          /* 2N = 20,480 (native PFFFT radix) */
    double fs;
    PFFFT_Setup *plan;
    Complex_float_t *code_fft[E1B_LIVE_MAX_PRNS + 1]; /* [1..36], each [fftlen] */
    float *code_time[E1B_LIVE_MAX_PRNS + 1];          /* [1..36], each [code_sp] (+1/-1) */
} e1b_batch_acq_ctx_t;

static int batch_acq_ctx_init(e1b_batch_acq_ctx_t *ctx, double fs)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->fs = fs;
    ctx->code_sp = (int)llround(fs * E1B_E1_CODE_PERIOD);
    int fftlen = 2 * ctx->code_sp;
    /* PFFFT requires valid radix-2/3/5 multiple of 32; 20480 = 2^12*5 is exact. */
    while (!pffft_is_valid_size(fftlen, PFFFT_COMPLEX)) {
        fftlen += 32;
    }
    ctx->fftlen = fftlen;
    ctx->plan = pffft_new_setup(fftlen, PFFFT_COMPLEX);
    if (!ctx->plan) return -1;

    Complex_float_t *tmp_in = (Complex_float_t *)pffft_aligned_malloc((size_t)fftlen * sizeof(Complex_float_t));
    float *work = (float *)pffft_aligned_malloc((size_t)(2 * fftlen) * sizeof(float));
    if (!tmp_in || !work) {
        if (tmp_in) pffft_aligned_free(tmp_in);
        if (work) pffft_aligned_free(work);
        pffft_destroy_setup(ctx->plan);
        ctx->plan = NULL;
        return -1;
    }

    for (int prn = 1; prn <= E1B_LIVE_MAX_PRNS; prn++) {
        e1b_signal_e1b_t sig;
        if (e1b_signal_e1b_init(&sig, prn) != 0) {
            pffft_aligned_free(tmp_in);
            pffft_aligned_free(work);
            return -1;
        }
        ctx->code_fft[prn] = (Complex_float_t *)pffft_aligned_malloc((size_t)fftlen * sizeof(Complex_float_t));
        ctx->code_time[prn] = (float *)malloc((size_t)ctx->code_sp * sizeof(float));
        if (!ctx->code_fft[prn] || !ctx->code_time[prn]) {
            pffft_aligned_free(tmp_in);
            pffft_aligned_free(work);
            return -1;
        }
        memset(tmp_in, 0, (size_t)fftlen * sizeof(Complex_float_t));
        for (int i = 0; i < ctx->code_sp; i++) {
            float cval = (float)sig.code[(long)i * E1B_E1_CODE_LEN / ctx->code_sp];
            ctx->code_time[prn][i] = cval;
            tmp_in[i] = cval + 0.0f * I;
        }
        pffft_transform_ordered(ctx->plan, (const float *)tmp_in,
                                (float *)ctx->code_fft[prn], work, PFFFT_FORWARD);
    }

    pffft_aligned_free(tmp_in);
    pffft_aligned_free(work);
    return 0;
}

static void batch_acq_ctx_free(e1b_batch_acq_ctx_t *ctx)
{
    if (!ctx) return;
    for (int prn = 1; prn <= E1B_LIVE_MAX_PRNS; prn++) {
        if (ctx->code_fft[prn]) {
            pffft_aligned_free(ctx->code_fft[prn]);
            ctx->code_fft[prn] = NULL;
        }
        free(ctx->code_time[prn]);
        ctx->code_time[prn] = NULL;
    }
    if (ctx->plan) {
        pffft_destroy_setup(ctx->plan);
        ctx->plan = NULL;
    }
}

typedef struct {
    const e1b_batch_acq_ctx_t *ctx;
    const Complex_float_t *raw_samples;
    int num_periods;
    /* Precomputed shared forward FFTs: fwd_ffts[p * shift_stride + r] has length fftlen */
    Complex_float_t *const *fwd_ffts;
    int shift_stride;
    int nfreqbin;
    double f_start;
    double step_hz;
    int ml_bins;
    int excl_win;
    float norm_scale;
    double cn0_thresh_db;
    double pspr_thresh;

    const int *prns;
    int n_prns;
    e1b_live_acq_hit_t *out_hits;
    atomic_int next_idx;
} batch_acq_job_t;

typedef struct {
    float p1_val;
    int   p1_tt;
    float p2_val;
    double row_sum;
} acq_row_summary_t;

static inline int circ_dist_int(int a, int b, int n)
{
    int d = abs(a - b);
    return (d > n / 2) ? (n - d) : d;
}

/* Local fine Doppler refinement (+/-100 Hz in 25 Hz steps + parabolic interp)
 * directly on the winning lag across all num_periods. Costs < 0.15 ms per hit. */
static double refine_doppler_local(
    const e1b_batch_acq_ctx_t *ctx,
    const Complex_float_t *raw_samples,
    int num_periods,
    int prn,
    int best_tt,
    double coarse_dopp_hz)
{
    const int N = ctx->code_sp;
    const float *code = ctx->code_time[prn];
    const double fs = ctx->fs;
    static const double offsets[9] = { -100.0, -75.0, -50.0, -25.0, 0.0, 25.0, 50.0, 75.0, 100.0 };
    double pwr[9];
    int best_k = 4;
    double best_p = -1.0;

    for (int k = 0; k < 9; k++) {
        double fd = coarse_dopp_hz + offsets[k];
        double w = -2.0 * M_PI * fd / fs;
        double cw = cos(w), sw = sin(w);
        double acc_p = 0.0;

        for (int p = 0; p < num_periods; p++) {
            const Complex_float_t *seg = raw_samples + (size_t)p * (size_t)N + (size_t)best_tt;
            double cr = 1.0, ci = 0.0;
            double sr = 0.0, si = 0.0;
            for (int n = 0; n < N; n++) {
                float xr = crealf(seg[n]);
                float xi = cimagf(seg[n]);
                float c = code[n];
                /* mix by exp(-j*2*pi*fd*n/fs) * code[n] */
                double mr = (xr * cr - xi * ci) * c;
                double mi = (xr * ci + xi * cr) * c;
                sr += mr;
                si += mi;
                double ncr = cr * cw - ci * sw;
                double nci = cr * sw + ci * cw;
                cr = ncr;
                ci = nci;
            }
            acc_p += sr * sr + si * si;
        }
        pwr[k] = acc_p;
        if (acc_p > best_p) {
            best_p = acc_p;
            best_k = k;
        }
    }

    double refined = coarse_dopp_hz + offsets[best_k];
    if (best_k > 0 && best_k < 8) {
        double delta = (double)interpolate_parabolic_1d(
            (float)pwr[best_k - 1], (float)pwr[best_k], (float)pwr[best_k + 1]);
        refined += delta * 25.0;
    }
    return refined;
}

static void *batch_acq_worker_fn(void *arg)
{
    batch_acq_job_t *job = (batch_acq_job_t *)arg;
    const e1b_batch_acq_ctx_t *ctx = job->ctx;
    const int N = ctx->code_sp;
    const int fftlen = ctx->fftlen;
    const int nfreqbin = job->nfreqbin;
    const int M = job->shift_stride;
    const int K = job->num_periods;
    const int excl = job->excl_win;
    const float norm_scale = job->norm_scale;

    Complex_float_t *ot = (Complex_float_t *)pffft_aligned_malloc((size_t)fftlen * sizeof(Complex_float_t));
    Complex_float_t *ifft_out = (Complex_float_t *)pffft_aligned_malloc((size_t)fftlen * sizeof(Complex_float_t));
    float *work = (float *)pffft_aligned_malloc((size_t)(2 * fftlen) * sizeof(float));
    float *row = (float *)malloc((size_t)N * sizeof(float));
    float *best_row = (float *)malloc((size_t)N * sizeof(float));
    acq_row_summary_t *sums = (acq_row_summary_t *)malloc((size_t)nfreqbin * sizeof(acq_row_summary_t));

    if (!ot || !ifft_out || !work || !row || !best_row || !sums) {
        if (ot) pffft_aligned_free(ot);
        if (ifft_out) pffft_aligned_free(ifft_out);
        if (work) pffft_aligned_free(work);
        free(row);
        free(best_row);
        free(sums);
        return NULL;
    }

    for (;;) {
        int idx = atomic_fetch_add(&job->next_idx, 1);
        if (idx >= job->n_prns) break;

        int prn = job->prns[idx];
        e1b_live_acq_hit_t *hit = &job->out_hits[idx];
        memset(hit, 0, sizeof(*hit));
        hit->prn = prn;
        if (prn < 1 || prn > E1B_LIVE_MAX_PRNS || !ctx->code_fft[prn]) continue;

        const Complex_float_t *xc = ctx->code_fft[prn];
        int best_bb = 0;
        int best_tt = 0;
        float max_val = -1.0f;
        double grand_sum = 0.0;

        for (int bb = 0; bb < nfreqbin; bb++) {
            int r = bb % M;
            int q = bb / M;
            int shift = q % fftlen;
            int split = fftlen - shift;

            memset(row, 0, (size_t)N * sizeof(float));

            for (int p = 0; p < K; p++) {
                const Complex_float_t *src = job->fwd_ffts[p * M + r];
                for (int ff = 0; ff < split; ff++) {
                    float ar = crealf(src[ff + shift]), ai = cimagf(src[ff + shift]);
                    float br = crealf(xc[ff]),          bi = cimagf(xc[ff]);
                    ot[ff] = (ar * br + ai * bi) + (ai * br - ar * bi) * I;
                }
                for (int ff = split; ff < fftlen; ff++) {
                    float ar = crealf(src[ff - split]), ai = cimagf(src[ff - split]);
                    float br = crealf(xc[ff]),          bi = cimagf(xc[ff]);
                    ot[ff] = (ar * br + ai * bi) + (ai * br - ar * bi) * I;
                }
                pffft_transform_ordered(ctx->plan, (const float *)ot,
                                        (float *)ifft_out, work, PFFFT_BACKWARD);
                for (int tt = 0; tt < N; tt++) {
                    float re = crealf(ifft_out[tt]);
                    float im = cimagf(ifft_out[tt]);
                    row[tt] += (re * re + im * im) * norm_scale;
                }
            }

            float p1_v = -1.0f;
            int p1_t = 0;
            double rsum = 0.0;
            for (int tt = 0; tt < N; tt++) {
                float v = row[tt];
                if (!isfinite(v)) continue;
                rsum += (double)v;
                if (v > p1_v) {
                    p1_v = v;
                    p1_t = tt;
                }
            }
            float p2_v = 0.0f;
            for (int tt = 0; tt < N; tt++) {
                if (circ_dist_int(tt, p1_t, N) <= excl) continue;
                float v = row[tt];
                if (isfinite(v) && v > p2_v) p2_v = v;
            }
            sums[bb].p1_val = p1_v;
            sums[bb].p1_tt = p1_t;
            sums[bb].p2_val = p2_v;
            sums[bb].row_sum = rsum;
            grand_sum += rsum;

            if (p1_v > max_val) {
                max_val = p1_v;
                best_bb = bb;
                best_tt = p1_t;
                memcpy(best_row, row, (size_t)N * sizeof(float));
            }
        }

        /* Exact 2D mainlobe exclusion for second_max & noise_floor matching peak_search.c */
        float second_max = 0.0f;
        double excl_sum = 0.0;
        size_t excl_cnt = 0;
        for (int bb = 0; bb < nfreqbin; bb++) {
            if (abs(bb - best_bb) > job->ml_bins) {
                if (sums[bb].p1_val > second_max) second_max = sums[bb].p1_val;
            } else {
                if (circ_dist_int(sums[bb].p1_tt, best_tt, N) > excl) {
                    if (sums[bb].p1_val > second_max) second_max = sums[bb].p1_val;
                } else {
                    if (sums[bb].p2_val > second_max) second_max = sums[bb].p2_val;
                }
                excl_sum += (double)sums[bb].p1_val;
                excl_cnt += (size_t)(2 * excl + 1);
            }
        }
        size_t total_cells = (size_t)nfreqbin * (size_t)N;
        size_t noise_cnt = (total_cells > excl_cnt) ? (total_cells - excl_cnt) : 1u;
        double noise_sum = (grand_sum > excl_sum) ? (grand_sum - excl_sum) : 0.0;
        float noise_floor = (float)(noise_sum / (double)noise_cnt);

        float pnr = (max_val <= 1e-12f) ? 0.0f : (noise_floor > 1e-12f ? (max_val / noise_floor) : INFINITY);
        float pspr = (max_val <= 1e-12f) ? 0.0f : (second_max > 1e-12f ? (max_val / second_max) : INFINITY);
        double cn0 = (double)calc_cn0_in_dB(pnr, (float)E1B_E1_CODE_PERIOD);

        /* Sub-sample parabolic code-lag interpolation on winning row */
        int tm1 = (best_tt - 1 + N) % N;
        int tp1 = (best_tt + 1) % N;
        double delta_t = (double)interpolate_parabolic_1d(best_row[tm1], best_row[best_tt], best_row[tp1]);
        double code_off = fmod((double)best_tt + delta_t, (double)N);
        if (code_off < 0.0) code_off += (double)N;

        /* Coarse parabolic Doppler estimate */
        double est_bin = (double)best_bb;
        if (best_bb > 0 && best_bb + 1 < nfreqbin &&
            circ_dist_int(sums[best_bb - 1].p1_tt, best_tt, N) <= excl &&
            circ_dist_int(sums[best_bb + 1].p1_tt, best_tt, N) <= excl) {
            est_bin += (double)interpolate_parabolic_1d(
                sums[best_bb - 1].p1_val, sums[best_bb].p1_val, sums[best_bb + 1].p1_val);
        }
        double dopp_hz = job->f_start + est_bin * job->step_hz;

        bool qualified = (cn0 >= job->cn0_thresh_db) && ((double)pspr >= job->pspr_thresh);
        if (qualified && job->raw_samples) {
            /* Refine Doppler to ~+/-5 Hz locally (well inside 4 ms Costas pull-in) */
            dopp_hz = refine_doppler_local(ctx, job->raw_samples, K, prn, best_tt, dopp_hz);
        }

        hit->acquired = qualified;
        hit->doppler_hz = dopp_hz;
        hit->code_offset_samples = code_off;
        hit->cn0_dbhz = cn0;
        hit->pspr = (double)pspr;
        hit->pnr = (double)pnr;
    }

    pffft_aligned_free(ot);
    pffft_aligned_free(ifft_out);
    pffft_aligned_free(work);
    free(row);
    free(best_row);
    free(sums);
    return NULL;
}

static int batch_acq_run_with_ctx(
    const e1b_batch_acq_ctx_t *ctx,
    const Complex_float_t *samples,
    size_t num_samples,
    const int *prns,
    int n_prns,
    int num_periods,
    double center_doppler_hz,
    double doppler_max_hz,
    double doppler_step_hz,
    double cn0_thresh_db,
    double pspr_thresh,
    int num_threads,
    e1b_live_acq_hit_t *out_hits)
{
    if (!ctx || !ctx->plan || !samples || !prns || n_prns <= 0 || !out_hits) return -1;
    const int N = ctx->code_sp;
    const int fftlen = ctx->fftlen;
    if (num_periods < 1) num_periods = 1;
    if (num_samples < (size_t)(num_periods + 1) * (size_t)N) return -1;
    if (doppler_step_hz <= 0.0) doppler_step_hz = ctx->fs / (double)fftlen;
    if (doppler_max_hz < 0.0) doppler_max_hz = 0.0;

    /* Align step to an exact divisor of fft_df = fs / fftlen (125 Hz -> M=1!) */
    const double fft_df = ctx->fs / (double)fftlen;
    int shift_stride = (int)llround(fft_df / doppler_step_hz);
    if (shift_stride < 1) shift_stride = 1;
    if (shift_stride > 16) shift_stride = 16;
    const double exact_step = fft_df / (double)shift_stride;

    int half_bins = (int)llround(doppler_max_hz / exact_step);
    int nfreqbin = 2 * half_bins + 1;
    double f_start = center_doppler_hz - (double)half_bins * exact_step;

    int total_ffts = num_periods * shift_stride;
    Complex_float_t **fwd_ffts = (Complex_float_t **)calloc((size_t)total_ffts, sizeof(Complex_float_t *));
    Complex_float_t *mixed = (Complex_float_t *)pffft_aligned_malloc((size_t)fftlen * sizeof(Complex_float_t));
    float *work = (float *)pffft_aligned_malloc((size_t)(2 * fftlen) * sizeof(float));
    if (!fwd_ffts || !mixed || !work) {
        free(fwd_ffts);
        if (mixed) pffft_aligned_free(mixed);
        if (work) pffft_aligned_free(work);
        return -1;
    }

    int alloc_ok = 1;
    for (int p = 0; p < num_periods && alloc_ok; p++) {
        const Complex_float_t *seg = samples + (size_t)p * (size_t)N;
        for (int r = 0; r < shift_stride; r++) {
            Complex_float_t *spec = (Complex_float_t *)pffft_aligned_malloc((size_t)fftlen * sizeof(Complex_float_t));
            if (!spec) { alloc_ok = 0; break; }
            fwd_ffts[p * shift_stride + r] = spec;
            double base_dopp = f_start + (double)r * exact_step;
            int corrlen = (2 * N < fftlen) ? (2 * N) : fftlen;
            mix_carrier_quarter_sin_lut(mixed, seg, (size_t)corrlen, base_dopp, 0.0, ctx->fs);
            if (fftlen > corrlen) {
                memset(&mixed[corrlen], 0, (size_t)(fftlen - corrlen) * sizeof(Complex_float_t));
            }
            pffft_transform_ordered(ctx->plan, (const float *)mixed, (float *)spec, work, PFFFT_FORWARD);
        }
    }
    pffft_aligned_free(mixed);
    pffft_aligned_free(work);

    if (!alloc_ok) {
        for (int i = 0; i < total_ffts; i++)
            if (fwd_ffts[i]) pffft_aligned_free(fwd_ffts[i]);
        free(fwd_ffts);
        return -1;
    }

    int excl_win = (int)llround((double)N / (double)E1B_E1_CODE_LEN * 2.0);
    if (excl_win < 4) excl_win = 4;
    double to_null = ctx->fs / ((double)N * exact_step);
    int ml_bins = (int)ceil(to_null);
    if (ml_bins < 1) ml_bins = 1;
    if (ml_bins > nfreqbin / 2) ml_bins = nfreqbin / 2;

    double inv_scale = 1.0 / ((double)fftlen * (double)N);
    batch_acq_job_t job;
    memset(&job, 0, sizeof(job));
    job.ctx = ctx;
    job.raw_samples = samples;
    job.num_periods = num_periods;
    job.fwd_ffts = fwd_ffts;
    job.shift_stride = shift_stride;
    job.nfreqbin = nfreqbin;
    job.f_start = f_start;
    job.step_hz = exact_step;
    job.ml_bins = ml_bins;
    job.excl_win = excl_win;
    job.norm_scale = (float)(inv_scale * inv_scale);
    job.cn0_thresh_db = cn0_thresh_db;
    job.pspr_thresh = pspr_thresh;
    job.prns = prns;
    job.n_prns = n_prns;
    job.out_hits = out_hits;
    atomic_init(&job.next_idx, 0);

    if (num_threads < 1) num_threads = 1;
    if (num_threads > n_prns) num_threads = n_prns;
    if (num_threads > 8) num_threads = 8;

    if (num_threads == 1) {
        batch_acq_worker_fn(&job);
    } else {
        pthread_t threads[8];
        int launched = 0;
        for (int t = 0; t < num_threads; t++) {
            if (pthread_create(&threads[t], NULL, batch_acq_worker_fn, &job) == 0) {
                launched++;
            }
        }
        if (launched == 0) {
            batch_acq_worker_fn(&job);
        } else {
            for (int t = 0; t < launched; t++) {
                pthread_join(threads[t], NULL);
            }
        }
    }

    for (int i = 0; i < total_ffts; i++) {
        if (fwd_ffts[i]) pffft_aligned_free(fwd_ffts[i]);
    }
    free(fwd_ffts);
    return 0;
}

int e1b_live_batch_acq_search(
    const Complex_float_t *samples,
    size_t num_samples,
    double fs,
    const int *prns,
    int n_prns,
    int num_periods,
    double center_doppler_hz,
    double doppler_max_hz,
    double doppler_step_hz,
    double cn0_thresh_db,
    double pspr_thresh,
    int num_threads,
    e1b_live_acq_hit_t *out_hits)
{
    e1b_batch_acq_ctx_t ctx;
    if (batch_acq_ctx_init(&ctx, fs) != 0) return -1;
    int rc = batch_acq_run_with_ctx(&ctx, samples, num_samples, prns, n_prns,
                                    num_periods, center_doppler_hz, doppler_max_hz,
                                    doppler_step_hz, cn0_thresh_db, pspr_thresh,
                                    num_threads, out_hits);
    batch_acq_ctx_free(&ctx);
    return rc;
}

/* =========================================================================
 * Detached Background Acquisition Thread
 * ========================================================================= */

typedef struct {
    int prn;
    double doppler_hz;
    double code_offset_samples;
    double cn0_dbhz;
    double pspr;
    uint64_t snap_start_sample;
    uint32_t segment_id;
    uint64_t continuity_gen;
} e1b_handoff_cand_t;

typedef struct {
    bool valid;
    double doppler_hz;
    uint32_t segment_id;
    uint64_t continuity_gen;
    double seen_ts;
} e1b_pending_confirm_t;

typedef struct {
    e1b_batch_acq_ctx_t batch_ctx;
    int num_periods;
    size_t snap_len; /* (num_periods + 1) * code_sp */
    double doppler_max_hz;
    double doppler_step_hz;
    double cn0_thresh_db;
    double pspr_thresh;
    int acq_threads;
    bool require_confirm;

    pthread_mutex_t mtx;
    pthread_cond_t cv;
    bool stop;
    bool job_ready;
    bool job_running;

    /* Owned contiguous snapshot copied by ingest loop */
    Complex_float_t *snap_buf;
    uint64_t snap_start_sample;
    uint32_t snap_segment_id;
    uint64_t snap_continuity_gen;
    double snap_ts;
    double search_center_hz;
    double search_span_hz;
    int search_threads;
    int target_prns[E1B_LIVE_MAX_PRNS];
    int n_target_prns;

    /* Pending 2nd-dwell confirmation state (worker-owned) */
    e1b_pending_confirm_t pending[E1B_LIVE_MAX_PRNS + 1];

    /* Completed confirmed candidates ready for tracking thread */
    e1b_handoff_cand_t ready[E1B_LIVE_MAX_PRNS];
    int n_ready;
    bool want_fast_confirm;
    int fast_confirm_prns[E1B_LIVE_MAX_PRNS];
    int n_fast_confirm_prns;

    uint64_t sweeps_run;
    uint64_t candidates_found;
    double last_sweep_ms;
    double max_sweep_ms;

    pthread_t thread;
    bool thread_started;
} e1b_acq_worker_t;

static void *e1b_acq_thread_main(void *arg)
{
    e1b_acq_worker_t *w = (e1b_acq_worker_t *)arg;
    e1b_live_acq_hit_t hits[E1B_LIVE_MAX_PRNS];
    int prns_local[E1B_LIVE_MAX_PRNS];
    Complex_float_t *work_snap = (Complex_float_t *)malloc(w->snap_len * sizeof(Complex_float_t));
    if (!work_snap) return NULL;

    for (;;) {
        pthread_mutex_lock(&w->mtx);
        while (!w->job_ready && !w->stop) {
            pthread_cond_wait(&w->cv, &w->mtx);
        }
        if (w->stop) {
            pthread_mutex_unlock(&w->mtx);
            break;
        }
        memcpy(work_snap, w->snap_buf, w->snap_len * sizeof(Complex_float_t));
        uint64_t snap_start = w->snap_start_sample;
        uint32_t snap_seg = w->snap_segment_id;
        uint64_t snap_gen = w->snap_continuity_gen;
        double snap_ts = w->snap_ts;
        double center_hz = w->search_center_hz;
        double span_hz = w->search_span_hz;
        int n_threads = (w->search_threads > 0) ? w->search_threads : w->acq_threads;
        int n_prns = w->n_target_prns;
        memcpy(prns_local, w->target_prns, (size_t)n_prns * sizeof(int));
        w->job_ready = false;
        w->job_running = true;
        pthread_mutex_unlock(&w->mtx);

        double t0 = mono_now_s();
        int rc = batch_acq_run_with_ctx(
            &w->batch_ctx, work_snap, w->snap_len,
            prns_local, n_prns, w->num_periods,
            center_hz, span_hz, w->doppler_step_hz,
            w->cn0_thresh_db, w->pspr_thresh,
            n_threads, hits);
        double elapsed_ms = (mono_now_s() - t0) * 1000.0;

        pthread_mutex_lock(&w->mtx);
        w->sweeps_run++;
        w->last_sweep_ms = elapsed_ms;
        if (elapsed_ms > w->max_sweep_ms) w->max_sweep_ms = elapsed_ms;
        w->want_fast_confirm = false;
        w->n_fast_confirm_prns = 0;

        if (rc == 0) {
            for (int i = 0; i < n_prns; i++) {
                const e1b_live_acq_hit_t *h = &hits[i];
                int prn = h->prn;
                if (prn < 1 || prn > E1B_LIVE_MAX_PRNS) continue;
                if (!h->acquired) {
                    /* Expire stale pending confirmations on miss */
                    if (w->pending[prn].valid && (snap_ts - w->pending[prn].seen_ts) > 4.0) {
                        w->pending[prn].valid = false;
                    }
                    continue;
                }
                w->candidates_found++;
                bool confirmed = !w->require_confirm;
                if (w->require_confirm) {
                    e1b_pending_confirm_t *pend = &w->pending[prn];
                    if (pend->valid &&
                        pend->segment_id == snap_seg &&
                        pend->continuity_gen == snap_gen &&
                        (snap_ts - pend->seen_ts) <= 5.0 &&
                        fabs(h->doppler_hz - pend->doppler_hz) <= 150.0) {
                        confirmed = true;
                        pend->valid = false;
                    } else {
                        pend->valid = true;
                        pend->doppler_hz = h->doppler_hz;
                        pend->segment_id = snap_seg;
                        pend->continuity_gen = snap_gen;
                        pend->seen_ts = snap_ts;
                        if (w->n_fast_confirm_prns < E1B_LIVE_MAX_PRNS) {
                            w->fast_confirm_prns[w->n_fast_confirm_prns++] = prn;
                            w->want_fast_confirm = true;
                        }
                    }
                }
                if (confirmed && w->n_ready < E1B_LIVE_MAX_PRNS) {
                    e1b_handoff_cand_t *c = &w->ready[w->n_ready++];
                    c->prn = prn;
                    c->doppler_hz = h->doppler_hz;
                    c->code_offset_samples = h->code_offset_samples;
                    c->cn0_dbhz = h->cn0_dbhz;
                    c->pspr = h->pspr;
                    c->snap_start_sample = snap_start;
                    c->segment_id = snap_seg;
                    c->continuity_gen = snap_gen;
                }
            }
        }
        w->job_running = false;
        pthread_mutex_unlock(&w->mtx);
    }

    free(work_snap);
    return NULL;
}

static int acq_worker_start(e1b_acq_worker_t *w, const e1b_live_opts_t *opts, double fs)
{
    memset(w, 0, sizeof(*w));
    if (batch_acq_ctx_init(&w->batch_ctx, fs) != 0) return -1;
    w->num_periods = (opts->acq_periods >= 1) ? opts->acq_periods : 4;
    w->snap_len = (size_t)(w->num_periods + 1) * (size_t)w->batch_ctx.code_sp;
    w->doppler_max_hz = (opts->acq_doppler_max_hz > 0.0) ? opts->acq_doppler_max_hz : 12000.0;
    w->doppler_step_hz = (opts->acq_doppler_step_hz > 0.0) ? opts->acq_doppler_step_hz : 125.0;
    w->cn0_thresh_db = (opts->acq_cn0_thresh_db > 0.0) ? opts->acq_cn0_thresh_db : 35.0;
    w->pspr_thresh = (opts->acq_pspr_thresh > 0.0) ? opts->acq_pspr_thresh : 2.0;
    w->acq_threads = (opts->acq_threads > 0) ? opts->acq_threads : 4;
    w->require_confirm = opts->require_confirm;

    w->snap_buf = (Complex_float_t *)malloc(w->snap_len * sizeof(Complex_float_t));
    if (!w->snap_buf) {
        batch_acq_ctx_free(&w->batch_ctx);
        return -1;
    }
    pthread_mutex_init(&w->mtx, NULL);
    pthread_cond_init(&w->cv, NULL);
    if (pthread_create(&w->thread, NULL, e1b_acq_thread_main, w) != 0) {
        pthread_cond_destroy(&w->cv);
        pthread_mutex_destroy(&w->mtx);
        free(w->snap_buf);
        batch_acq_ctx_free(&w->batch_ctx);
        return -1;
    }
    w->thread_started = true;
    return 0;
}

static void acq_worker_stop_and_free(e1b_acq_worker_t *w)
{
    if (!w) return;
    if (w->thread_started) {
        pthread_mutex_lock(&w->mtx);
        w->stop = true;
        pthread_cond_signal(&w->cv);
        pthread_mutex_unlock(&w->mtx);
        pthread_join(w->thread, NULL);
        w->thread_started = false;
    }
    pthread_cond_destroy(&w->cv);
    pthread_mutex_destroy(&w->mtx);
    free(w->snap_buf);
    w->snap_buf = NULL;
    batch_acq_ctx_free(&w->batch_ctx);
}

/* =========================================================================
 * Defaults & Live Execution Engine
 * ========================================================================= */

void e1b_live_opts_default(e1b_live_opts_t *opts, gnss_rxcap_v1_backend_t backend)
{
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->backend = backend;
    opts->device = (backend == GNSS_RXCAP_V1_BACKEND_RTLSDR) ? "0" : NULL;
    opts->center_hz = E1B_L1_HZ;             /* 1,575,420,000 Hz */
    opts->sampling_freq = (backend == GNSS_RXCAP_V1_BACKEND_HACKRF) ? 8.192e6 : 2.56e6;
    opts->rtlsdr_gain_db = 49.6;             /* Phase 0.3 E1 bench-qualified (RMS=3.09 LSB, 0% clip) */
    opts->hackrf_lna_db = 32;
    opts->hackrf_vga_db = 30;
    opts->hackrf_amp_enable = false;
    opts->bias_tee_enable = (backend == GNSS_RXCAP_V1_BACKEND_RTLSDR);
    opts->dc_block_enable = true;
    opts->ppm_correction = 0;

    opts->duration_s = 0.0;
    opts->max_channels = E1B_LIVE_MAX_CHANNELS;
    opts->acq_periods = 6;                   /* 6 overlapping 2N periods (24 ms noncoh) from 28 ms (7-period) snap */
    opts->acq_doppler_max_hz = 12000.0;
    opts->acq_doppler_step_hz = 125.0;       /* Fs / 20480 exact => M=1 single fwd FFT/period */
    opts->acq_cn0_thresh_db = 33.5;          /* 6-period noncoh lowers noise tail; 2nd-dwell confirms */
    opts->acq_pspr_thresh = 1.9;
    opts->acq_period_ms = 1500;
    opts->acq_threads = 4;
    opts->require_confirm = true;
    opts->max_handoff_age_s = 0.50;

    opts->invert_spectrum = false;
    opts->loop_filter = E1B_LOOP_FILTER_DEFAULT;
    opts->enable_alt = false;                /* 100% autonomous by default */
    opts->target_alt = 0.0;
    opts->enable_raim = true;
    opts->enable_tropo = true;
    /* NeQuick-G SFU->TECU conversion fixed in libgnss-util@6dd44a7 (matches e1c_live_engine.c). */
    opts->enable_iono = true;
    opts->enable_hatch = true;
    opts->max_coast_s = 0.25;
    opts->max_pos_error_m = 30.0;
}

static int gst_month_from_week_tow(uint32_t gst_week, double tow_s)
{
    if (gst_week == 0u) return 1;
    /* GST epoch = 1999-08-22 00:00:00 UTC (Unix 935280000 s) */
    time_t unix_t = (time_t)(935280000.0 + (double)gst_week * 604800.0 + tow_s - 18.0);
    struct tm tm_utc;
    if (gmtime_r(&unix_t, &tm_utc) != NULL && tm_utc.tm_mon >= 0 && tm_utc.tm_mon <= 11) {
        return tm_utc.tm_mon + 1;
    }
    return 1;
}

static void write_live_json_summary(
    FILE *jf,
    const e1b_live_opts_t *opts,
    const e1b_live_summary_t *sum,
    const E1B_Channel_t *chans,
    int n_chans)
{
    if (!jf || !sum) return;
    fprintf(jf, "{\n");
    fprintf(jf, "  \"constellation\": \"GAL\",\n");
    fprintf(jf, "  \"signal\": \"E1B\",\n");
    fprintf(jf, "  \"mode\": \"realtime-live-rxcap-v1\",\n");
    fprintf(jf, "  \"session_id\": \"%s\",\n", sum->rx_info.session_id);
    fprintf(jf, "  \"source_identity\": \"%s\",\n", sum->rx_info.device_identity);
    fprintf(jf, "  \"s3_receipt_complete\": %s,\n", sum->s3_receipt_complete ? "true" : "false");
    fprintf(jf, "  \"hardware\": {\n");
    fprintf(jf, "    \"backend\": %d,\n", (int)sum->rx_info.backend);
    fprintf(jf, "    \"driver_lib_path\": \"%s\",\n", sum->rx_info.driver_lib_path);
    fprintf(jf, "    \"device_identity\": \"%s\",\n", sum->rx_info.device_identity);
    fprintf(jf, "    \"center_hz\": %.1f,\n", sum->rx_info.center_hz);
    fprintf(jf, "    \"requested_rate_hz\": %.1f,\n", sum->rx_info.requested_rate_hz);
    fprintf(jf, "    \"configured_rate_hz\": %.1f,\n", sum->rx_info.configured_rate_hz);
    fprintf(jf, "    \"applied_gain_db\": %.2f,\n", sum->rx_info.applied_gain_db);
    fprintf(jf, "    \"wire_format\": %d,\n", (int)sum->rx_info.wire_format);
    fprintf(jf, "    \"bias_tee_open\": %d,\n", (int)sum->rx_info.bias_tee_state);
    fprintf(jf, "    \"bias_tee_final\": %d,\n", (int)sum->rx_stats.bias_tee_state);
    fprintf(jf, "    \"block_complex_samples\": %u,\n", (unsigned)sum->rx_info.block_complex_samples);
    fprintf(jf, "    \"ring_slots\": %u\n", (unsigned)sum->rx_info.ring_slots);
    fprintf(jf, "  },\n");
    fprintf(jf, "  \"transport\": {\n");
    fprintf(jf, "    \"device_identity\": \"%s\",\n", sum->rx_info.device_identity);
    fprintf(jf, "    \"iq_recording_disabled\": %s,\n", (sum->rx_stats.recorded_pairs == 0u) ? "true" : "false");
    fprintf(jf, "    \"wall_elapsed_s\": %.3f,\n", sum->wall_elapsed_s);
    fprintf(jf, "    \"stream_elapsed_s\": %.3f,\n", sum->stream_elapsed_s);
    fprintf(jf, "    \"total_blocks_read\": %llu,\n", (unsigned long long)sum->total_blocks_read);
    fprintf(jf, "    \"total_pairs_read\": %llu,\n", (unsigned long long)sum->total_pairs_read);
    fprintf(jf, "    \"total_periods_processed\": %llu,\n", (unsigned long long)sum->total_periods_processed);
    fprintf(jf, "    \"trailing_fragment_pairs\": %llu,\n", (unsigned long long)sum->trailing_fragment_pairs);
    fprintf(jf, "    \"incoming_valid_pairs\": %llu,\n", (unsigned long long)sum->rx_stats.incoming_valid_pairs);
    fprintf(jf, "    \"published_pairs\": %llu,\n", (unsigned long long)sum->rx_stats.published_pairs);
    fprintf(jf, "    \"consumed_pairs\": %llu,\n", (unsigned long long)sum->rx_stats.consumed_pairs);
    fprintf(jf, "    \"host_dropped_blocks\": %llu,\n", (unsigned long long)sum->rx_stats.host_dropped_blocks);
    fprintf(jf, "    \"host_dropped_pairs\": %llu,\n", (unsigned long long)sum->rx_stats.host_dropped_pairs);
    fprintf(jf, "    \"downstream_skipped_pairs\": %llu,\n", (unsigned long long)sum->downstream_skipped_pairs);
    fprintf(jf, "    \"exact_gap_events\": %llu,\n", (unsigned long long)sum->exact_gap_events);
    fprintf(jf, "    \"exact_gap_pairs\": %llu,\n", (unsigned long long)sum->exact_gap_pairs);
    fprintf(jf, "    \"unknown_break_events\": %llu,\n", (unsigned long long)sum->unknown_break_events);
    fprintf(jf, "    \"recorded_pairs\": %llu,\n", (unsigned long long)sum->rx_stats.recorded_pairs);
    fprintf(jf, "    \"ring_high_water\": %u,\n", (unsigned)sum->rx_stats.ring_high_water);
    fprintf(jf, "    \"jitter_events\": %llu,\n", (unsigned long long)sum->rx_stats.jitter_events);
    fprintf(jf, "    \"terminal_reason\": %d,\n", (int)sum->rx_stats.terminal_reason);
    fprintf(jf, "    \"terminal_rc\": %d\n", sum->terminal_rc);
    fprintf(jf, "  },\n");
    fprintf(jf, "  \"realtime_perf\": {\n");
    fprintf(jf, "    \"block_service_p50_ms\": %.3f,\n", sum->block_service_p50_ms);
    fprintf(jf, "    \"block_service_p95_ms\": %.3f,\n", sum->block_service_p95_ms);
    fprintf(jf, "    \"block_service_p99_ms\": %.3f,\n", sum->block_service_p99_ms);
    fprintf(jf, "    \"block_service_max_ms\": %.3f,\n", sum->block_service_max_ms);
    fprintf(jf, "    \"queued_age_p99_ms\": %.3f,\n", sum->queued_age_p99_ms);
    fprintf(jf, "    \"queued_age_max_ms\": %.3f,\n", sum->queued_age_max_ms);
    fprintf(jf, "    \"deadline_misses_8ms\": %llu,\n", (unsigned long long)sum->deadline_misses_8ms);
    fprintf(jf, "    \"acq_sweeps_run\": %llu,\n", (unsigned long long)sum->acq_sweeps_run);
    fprintf(jf, "    \"acq_candidates_found\": %llu,\n", (unsigned long long)sum->acq_candidates_found);
    fprintf(jf, "    \"acq_confirmed_handoffs\": %llu,\n", (unsigned long long)sum->acq_confirmed_handoffs);
    fprintf(jf, "    \"acq_stale_rejected\": %llu,\n", (unsigned long long)sum->acq_stale_rejected);
    fprintf(jf, "    \"last_acq_sweep_ms\": %.2f,\n", sum->last_acq_sweep_ms);
    fprintf(jf, "    \"max_acq_sweep_ms\": %.2f,\n", sum->max_acq_sweep_ms);
    fprintf(jf, "    \"max_handoff_age_ms\": %.2f,\n", sum->max_handoff_age_ms);
    fprintf(jf, "    \"peak_rss_mib\": %.2f\n", sum->peak_rss_mib);
    fprintf(jf, "  },\n");
    fprintf(jf, "  \"navigation\": {\n");
    fprintf(jf, "    \"aiding_mode\": \"%s\",\n", opts->enable_alt ? "height-aided" : "autonomous");
    fprintf(jf, "    \"svs_acquired\": %d,\n", sum->svs_acquired);
    fprintf(jf, "    \"svs_tracked_final\": %d,\n", sum->svs_tracked_final);
    fprintf(jf, "    \"svs_with_words\": %d,\n", sum->svs_with_words);
    fprintf(jf, "    \"svs_with_eph\": %d,\n", sum->svs_with_eph);
    fprintf(jf, "    \"total_words_ok\": %llu,\n", (unsigned long long)sum->total_words_ok);
    fprintf(jf, "    \"total_crc_attempts\": %llu,\n", (unsigned long long)sum->total_crc_attempts);
    fprintf(jf, "    \"total_crc_ok\": %llu,\n", (unsigned long long)sum->total_crc_ok);
    fprintf(jf, "    \"total_crc_fail\": %llu,\n", (unsigned long long)sum->total_crc_fail);
    fprintf(jf, "    \"ttfl_s\": %.3f,\n", sum->ttfl_s);
    fprintf(jf, "    \"first_word_s\": %.3f,\n", sum->first_word_s);
    fprintf(jf, "    \"first_eph_s\": %.3f,\n", sum->first_eph_s);
    fprintf(jf, "    \"first_fix_s\": %.3f,\n", sum->first_fix_s);
    fprintf(jf, "    \"pvt_epochs_attempted\": %d,\n", sum->pvt_epochs_attempted);
    fprintf(jf, "    \"pvt_fixes_valid\": %d,\n", sum->pvt_fixes_valid);
    fprintf(jf, "    \"pvt_fixes_autonomous\": %d,\n", sum->pvt_fixes_autonomous);
    fprintf(jf, "    \"max_consec_autonomous\": %d,\n", sum->max_consec_autonomous);
    fprintf(jf, "    \"last_lat_deg\": %.8f,\n", sum->last_lat_deg);
    fprintf(jf, "    \"last_lon_deg\": %.8f,\n", gnss_normalize_lon_deg(sum->last_lon_deg));
    fprintf(jf, "    \"last_alt_m\": %.3f,\n", sum->last_alt_m);
    fprintf(jf, "    \"last_pdop\": %.2f,\n", sum->last_pdop);
    fprintf(jf, "    \"subframes_accepted\": %llu,\n", (unsigned long long)sum->total_crc_ok);
    fprintf(jf, "    \"channels\": [");
    bool first_nav_ch = true;
    for (int i = 0; i < n_chans; i++) {
        const E1B_Channel_t *c = &chans[i];
        if (c->locks == 0) continue;
        double cn0_v = (c->mean_cn0 > 0.0) ? c->mean_cn0 : c->trk.cn0;
        bool rf_eph = c->nav.eph_from_rf && e1b_ephemeris_is_valid(&c->nav.eph) && (c->nav.crc_ok > 0);
        int32_t iod = rf_eph ? ((c->nav.committed_iodnav >= 0) ? c->nav.committed_iodnav : (int32_t)c->nav.eph.iode) : -1;
        fprintf(jf, "%s\n      {\"prn\": %d, \"mean_cn0_dbhz\": %.2f, \"mean_doppler_hz\": %.2f, "
                    "\"bit_synced\": %s, \"nav_synced\": %s, \"eph_valid\": %s, \"iod\": %d, \"crc_ok\": %lu}",
                first_nav_ch ? "" : ",",
                c->prn, cn0_v, c->trk.doppler_hz,
                (c->nav.crc_ok > 0) ? "true" : "false",
                (c->nav.crc_ok > 0) ? "true" : "false",
                rf_eph ? "true" : "false",
                (int)iod, c->nav.crc_ok);
        first_nav_ch = false;
    }
    fprintf(jf, "\n    ]\n");
    fprintf(jf, "  },\n");
    if (sum->truth_evaluated) {
        fprintf(jf, "  \"truth_eval\": {\n");
        fprintf(jf, "    \"truth_lat_deg\": %.8f,\n", opts->truth_lat_deg);
        fprintf(jf, "    \"truth_lon_deg\": %.8f,\n", opts->truth_lon_deg);
        fprintf(jf, "    \"truth_alt_m\": %.3f,\n", opts->truth_alt_m);
        fprintf(jf, "    \"mean_2d_err_m\": %.3f,\n", sum->mean_2d_err_m);
        fprintf(jf, "    \"median_2d_err_m\": %.3f,\n", sum->median_2d_err_m);
        fprintf(jf, "    \"p95_2d_err_m\": %.3f,\n", sum->p95_2d_err_m);
        fprintf(jf, "    \"mean_3d_err_m\": %.3f,\n", sum->mean_3d_err_m);
        fprintf(jf, "    \"p95_3d_err_m\": %.3f,\n", sum->p95_3d_err_m);
        fprintf(jf, "    \"pass\": %s\n", sum->truth_pass ? "true" : "false");
        fprintf(jf, "  },\n");
    }
    fprintf(jf, "  \"sats\": [\n");
    bool first = true;
    for (int i = 0; i < n_chans; i++) {
        const E1B_Channel_t *c = &chans[i];
        if (c->locks == 0) continue;
        if (!first) fprintf(jf, ",\n");
        first = false;
        const ephem_t *e = &c->nav.eph;
        double t_tx = 0.0; uint32_t wk = 0;
        bool has_tx = sv_t_tx(c, &t_tx, &wk);
        fprintf(jf, "    {\"prn\": %d, \"tracking\": %s, \"locks\": %lu, \"cn0\": %.1f, \"peak_cn0\": %.1f, "
                    "\"doppler_hz\": %.1f, \"words_ok\": %lu, \"crc_ok\": %lu, \"crc_fail\": %lu, \"crc_fail_after_ok\": %lu, "
                    "\"eph_valid\": %s, \"healthy\": %s, \"iodnav\": %u, \"week\": %u, \"tow\": %u, "
                    "\"svhlth\": %u, \"dvs\": %u, \"bgd_e5b\": %.6e, \"has_anchor\": %s, \"t_tx_week\": %u, \"t_tx_tow\": %.6f}",
                c->prn, e1b_channel_is_tracking(c) ? "true" : "false",
                c->locks, c->trk.cn0, c->peak_cn0, c->trk.doppler_hz,
                c->nav.words_ok, c->nav.crc_ok, c->nav.crc_fail, c->nav.crc_fail_after_ok,
                e1b_ephemeris_is_valid(e) ? "true" : "false",
                e1b_channel_is_healthy_for_pvt(c) ? "true" : "false",
                (unsigned)e->iode, (unsigned)e->toe.week, (unsigned)e->tow,
                (unsigned)e->svhlth, (unsigned)c->nav.e1b_dvs, (double)e->tgd[1],
                has_tx ? "true" : "false", (unsigned)wk, t_tx);
    }
    fprintf(jf, "\n  ]\n}\n");
}

static void e1b_live_restore_solver_globals(bool disable_atmos, bool enable_tropo,
                                             bool enable_iono, bool enable_tgd)
{
    pvt_solver_set_disable_atmos(disable_atmos);
    pvt_solver_set_enable_tropo(enable_tropo);
    pvt_solver_set_enable_iono(enable_iono);
    pvt_solver_set_enable_tgd(enable_tgd);
}

static bool e1b_live_exact_iono_delays(const pvt_obs_t *obs, int num_obs,
                                       const double seed_xyz[3],
                                       const Ionoutc_t *ion, galtime_t g,
                                       double delays_out[MAX_SATS])
{
    if (!obs || num_obs <= 0 || num_obs > MAX_SATS || !seed_xyz || !ion || !delays_out)
        return false;
    if (!isfinite(seed_xyz[0]) || !isfinite(seed_xyz[1]) || !isfinite(seed_xyz[2]))
        return false;
    double rx_llh[3];
    xyz2llh(rx_llh, seed_xyz);
    double t[3][3];
    ltcmat(t, rx_llh);
    for (int i = 0; i < num_obs; i++) {
        double sat_xyz[3] = { obs[i].sv_x, obs[i].sv_y, obs[i].sv_z };
        if (!isfinite(sat_xyz[0]) || !isfinite(sat_xyz[1]) || !isfinite(sat_xyz[2]))
            return false;
        double sat_llh[3];
        xyz2llh(sat_llh, sat_xyz);
        double rel[3] = {
            sat_xyz[0] - seed_xyz[0],
            sat_xyz[1] - seed_xyz[1],
            sat_xyz[2] - seed_xyz[2]
        };
        double neu[3], azel[2];
        ecef2neu(neu, rel, &t[0][0]);
        neu2azel(azel, neu);
        double delay = calc_galileo_nequick_delay(ion, g, rx_llh, sat_llh,
                                                  azel, 1575.42e6);
        if (!isfinite(delay)) return false;
        delays_out[i] = delay;
    }
    return true;
}

int e1b_live_run(const e1b_live_opts_t *opts, e1b_live_summary_t *out_summary)
{
    if (!opts) return -1;

    bool saved_disable_atmos = pvt_solver_get_disable_atmos();
    bool saved_enable_tropo = pvt_solver_get_enable_tropo();
    bool saved_enable_iono = pvt_solver_get_enable_iono();
    bool saved_enable_tgd = pvt_solver_get_enable_tgd();

    e1b_live_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    sum.ttfl_s = -1.0;
    sum.first_word_s = -1.0;
    sum.first_eph_s = -1.0;
    sum.first_fix_s = -1.0;
    sum.s3_receipt_complete = true;
    sum.terminal_rc = 0;

    gnss_rxcap_v1_t *rxcap = opts->external_rxcap;
    bool owns_rxcap = (rxcap == NULL);
    char err_buf[256] = {0};

    if (owns_rxcap) {
        gnss_rxcap_v1_cfg_t cfg;
        gnss_rxcap_v1_cfg_init(&cfg, opts->backend, GNSS_RXCAP_V1_PROFILE_CUSTOM);
        cfg.device = opts->device;
        cfg.center_hz = (opts->center_hz > 0.0) ? opts->center_hz : E1B_L1_HZ;
        cfg.sample_rate_hz = (opts->sampling_freq > 0.0) ? opts->sampling_freq : 2.56e6;
        cfg.filter_bw_hz = opts->filter_bw_hz;
        int code_sp_cfg = (int)llround(cfg.sample_rate_hz * E1B_E1_CODE_PERIOD);
        /* 8 ms = 2 x 4 ms exact E1B primary periods (20,480 pairs at 2.56 MS/s) */
        cfg.block_complex_samples = (size_t)(2 * code_sp_cfg);
        cfg.ring_slots = 16;
        cfg.rtlsdr_gain_db = (opts->rtlsdr_gain_db > 0.0) ? opts->rtlsdr_gain_db : 49.6;
        cfg.hackrf_lna_db = opts->hackrf_lna_db;
        cfg.hackrf_vga_db = opts->hackrf_vga_db;
        cfg.hackrf_amp_enable = opts->hackrf_amp_enable;
        cfg.bias_tee_enable = opts->bias_tee_enable;
        cfg.dc_block_enable = opts->dc_block_enable;
        cfg.ppm_correction = opts->ppm_correction;
        cfg.record_stem_path = NULL; /* ZERO RF disk caching */
        cfg.session_id = opts->session_id;
        if (opts->duration_s > 0.0) {
            cfg.max_samples = (uint64_t)llround(opts->duration_s * cfg.sample_rate_hz);
        }

        gnss_rxcap_v1_status_t st = gnss_rxcap_v1_open(&rxcap, &cfg, err_buf, sizeof(err_buf));
        if (st != GNSS_RXCAP_V1_OK || !rxcap) {
            fprintf(stderr, "[E1B-LIVE] gnss_rxcap_v1_open failed (%d): %s\n", (int)st, err_buf);
            sum.terminal_rc = -1;
            e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                            saved_enable_iono, saved_enable_tgd);
            if (out_summary) *out_summary = sum;
            return -1;
        }
    }

    /* Validate negotiated hardware/stream parameters BEFORE constructing DSP state */
    memset(&sum.rx_info, 0, sizeof(sum.rx_info));
    sum.rx_info.struct_size = (uint32_t)sizeof(sum.rx_info);
    sum.rx_info.abi_version = GNSS_RXCAP_V1_ABI_VERSION;
    if (gnss_rxcap_v1_info(rxcap, &sum.rx_info) != GNSS_RXCAP_V1_OK) {
        fprintf(stderr, "[E1B-LIVE] gnss_rxcap_v1_info failed\n");
        if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
        sum.terminal_rc = -2;
        e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                        saved_enable_iono, saved_enable_tgd);
        if (out_summary) *out_summary = sum;
        return -2;
    }

    double fs = (sum.rx_info.configured_rate_hz > 0.0) ? sum.rx_info.configured_rate_hz : opts->sampling_freq;
    if (opts->sampling_freq > 0.0 && fabs(fs - opts->sampling_freq) > 50.0) {
        fprintf(stderr, "[E1B-LIVE] Configured rate %.1f Hz mismatches requested %.1f Hz — aborting\n",
                fs, opts->sampling_freq);
        if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
        sum.terminal_rc = -3;
        e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                        saved_enable_iono, saved_enable_tgd);
        if (out_summary) *out_summary = sum;
        return -3;
    }
    if (opts->backend == GNSS_RXCAP_V1_BACKEND_RTLSDR &&
        sum.rx_info.wire_format != GNSS_RXCAP_V1_WIRE_CU8) {
        fprintf(stderr, "[E1B-LIVE] Unexpected wire format %d for RTL-SDR (expected CU8)\n",
                (int)sum.rx_info.wire_format);
        if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
        sum.terminal_rc = -4;
        e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                        saved_enable_iono, saved_enable_tgd);
        if (out_summary) *out_summary = sum;
        return -4;
    }

    const int code_sp = (int)llround(fs * E1B_E1_CODE_PERIOD);
    const size_t blk_cap = (sum.rx_info.block_complex_samples > 0)
                         ? (size_t)sum.rx_info.block_complex_samples
                         : (size_t)(2 * code_sp);

    /* Build PRN whitelist (default 1..36) */
    int prn_list[E1B_LIVE_MAX_PRNS];
    int n_prn_list = 0;
    if (opts->n_prns > 0) {
        for (int i = 0; i < opts->n_prns && n_prn_list < E1B_LIVE_MAX_PRNS; i++) {
            if (opts->prns[i] >= 1 && opts->prns[i] <= E1B_LIVE_MAX_PRNS) {
                prn_list[n_prn_list++] = opts->prns[i];
            }
        }
    } else {
        for (int p = 1; p <= E1B_LIVE_MAX_PRNS; p++) prn_list[n_prn_list++] = p;
    }
    const int max_chans = (opts->max_channels > 0 && opts->max_channels <= E1B_LIVE_MAX_PRNS)
                        ? opts->max_channels : E1B_LIVE_MAX_CHANNELS;

    /* Allocate lightweight tracking-only channel pool (NO 675 MiB acq workspaces!) */
    E1B_Channel_t *chans = (E1B_Channel_t *)calloc((size_t)n_prn_list, sizeof(E1B_Channel_t));
    if (!chans) {
        if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
        sum.terminal_rc = -5;
        e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                        saved_enable_iono, saved_enable_tgd);
        if (out_summary) *out_summary = sum;
        return -5;
    }
    for (int i = 0; i < n_prn_list; i++) {
        if (e1b_channel_init_tracking_only(&chans[i], prn_list[i], fs, 0.0,
                                           opts->invert_spectrum, opts->verbose,
                                           opts->loop_filter) != 0) {
            for (int j = 0; j < i; j++) e1b_channel_free(&chans[j]);
            free(chans);
            if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
            sum.terminal_rc = -6;
            e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                            saved_enable_iono, saved_enable_tgd);
            if (out_summary) *out_summary = sum;
            return -6;
        }
    }

    e1b_acq_worker_t acq_worker;
    if (acq_worker_start(&acq_worker, opts, fs) != 0) {
        for (int i = 0; i < n_prn_list; i++) e1b_channel_free(&chans[i]);
        free(chans);
        if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
        sum.terminal_rc = -7;
        e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                        saved_enable_iono, saved_enable_tgd);
        if (out_summary) *out_summary = sum;
        return -7;
    }

    /* Buffers: read_buf (interleaved floats) + carry_buf (P_prev + incoming block) + snap_stage */
    float *read_iq = (float *)malloc(blk_cap * 2u * sizeof(float));
    size_t carry_cap = (size_t)(2 * code_sp) + blk_cap + (size_t)code_sp;
    Complex_f_t *carry_buf = (Complex_f_t *)malloc(carry_cap * sizeof(Complex_f_t));
    Complex_float_t *snap_stage = (Complex_float_t *)malloc(acq_worker.snap_len * sizeof(Complex_float_t));
    if (!read_iq || !carry_buf || !snap_stage) {
        free(read_iq); free(carry_buf); free(snap_stage);
        acq_worker_stop_and_free(&acq_worker);
        for (int i = 0; i < n_prn_list; i++) e1b_channel_free(&chans[i]);
        free(chans);
        if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
        sum.terminal_rc = -8;
        e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                        saved_enable_iono, saved_enable_tgd);
        if (out_summary) *out_summary = sum;
        return -8;
    }

    /* Optional S3 off-thread provenance JSONL exporter (--s3-jsonl) */
    gnss_recv_json_exporter_v2_t *s3_exp = NULL;
    if (opts->s3_jsonl_out_path && opts->s3_jsonl_out_path[0] != '\0') {
        s3_exp = gnss_recv_json_v2_create(opts->s3_jsonl_out_path, 512);
        if (!s3_exp) {
            fprintf(stderr, "[E1B-LIVE] Failed to create S3 JSONL exporter at '%s'\n", opts->s3_jsonl_out_path);
            free(read_iq); free(carry_buf); free(snap_stage);
            acq_worker_stop_and_free(&acq_worker);
            for (int i = 0; i < n_prn_list; i++) e1b_channel_free(&chans[i]);
            free(chans);
            if (owns_rxcap) gnss_rxcap_v1_close(rxcap);
            sum.s3_receipt_complete = false;
            sum.terminal_rc = -11;
            e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                            saved_enable_iono, saved_enable_tgd);
            if (out_summary) *out_summary = sum;
            return -11;
        }
        gnss_recv_json_v2_set_run_id(s3_exp,
            sum.rx_info.session_id[0] ? sum.rx_info.session_id : "e1b-live");
    }

    /* Optional legacy streaming JSONL epoch log (only if s3_jsonl_out_path is not used) */
    FILE *jsonl_fp = NULL;
    char auto_jsonl_path[512] = {0};
    if (opts->jsonl_out_path && opts->jsonl_out_path[0] != '\0') {
        jsonl_fp = fopen(opts->jsonl_out_path, "w");
    } else if (!s3_exp && opts->json_out_path && opts->json_out_path[0] != '\0' && strcmp(opts->json_out_path, "-") != 0) {
        snprintf(auto_jsonl_path, sizeof(auto_jsonl_path), "%s.jsonl", opts->json_out_path);
        jsonl_fp = fopen(auto_jsonl_path, "w");
    }

    /* External-only truth ECEF (NEVER passed into pvt_cfg!) */
    double truth_xyz[3] = {0.0, 0.0, 0.0};
    double truth_lat_rad = 0.0, truth_lon_rad = 0.0;
    if (opts->has_truth) {
        truth_lat_rad = opts->truth_lat_deg * (M_PI / 180.0);
        truth_lon_rad = opts->truth_lon_deg * (M_PI / 180.0);
        double tlla[3] = { truth_lat_rad, truth_lon_rad, opts->truth_alt_m };
        llh2xyz(truth_xyz, tlla);
    }

    /* Configure shared PVT solver atmospheric/TGD settings */
    pvt_solver_set_enable_tgd(true);
    pvt_solver_set_enable_tropo(opts->enable_tropo);
    pvt_solver_set_enable_iono(opts->enable_iono);

    gnss_hatch_bank_t hatch_bank;
    gnss_hatch_bank_init(&hatch_bank, 25, 2.5);

    e1b_stat_vec_t svc_ms_vec, age_ms_vec, err2d_vec, err3d_vec;
    stat_vec_init(&svc_ms_vec);
    stat_vec_init(&age_ms_vec);
    stat_vec_init(&err2d_vec);
    stat_vec_init(&err3d_vec);

    /* Install strictly async-signal-safe SIGINT/SIGTERM handlers for Bias-T teardown */
    struct sigaction sa_new, sa_old_int, sa_old_term;
    memset(&sa_new, 0, sizeof(sa_new));
    sa_new.sa_handler = e1b_live_sig_handler;
    sigemptyset(&sa_new.sa_mask);
    g_e1b_live_sig_stop = 0;
    sigaction(SIGINT, &sa_new, &sa_old_int);
    sigaction(SIGTERM, &sa_new, &sa_old_term);

    double t_wall_start = mono_now_s();
    uint64_t carry_len = 0;

    if (owns_rxcap) {
        gnss_rxcap_v1_status_t st = gnss_rxcap_v1_start(rxcap);
        if (st != GNSS_RXCAP_V1_OK) {
            fprintf(stderr, "[E1B-LIVE] gnss_rxcap_v1_start failed (%d)\n", (int)st);
            sum.terminal_rc = -9;
            goto cleanup;
        }
    }

    fprintf(stderr,
            "[E1B-LIVE] Native zero-cache stream active: %s (%s) Fc=%.3f MHz Fs=%.3f MS/s "
            "Gain=%.1f dB BiasT=%d Blk=%zu (%.1f ms) PRNs=%d Acq=2N(%d)-M1\n",
            sum.rx_info.device_identity, sum.rx_info.driver_lib_path,
            sum.rx_info.center_hz / 1e6, fs / 1e6, sum.rx_info.applied_gain_db,
            (int)sum.rx_info.bias_tee_state, blk_cap, 1000.0 * (double)blk_cap / fs,
            n_prn_list, acq_worker.batch_ctx.fftlen);

    t_wall_start = mono_now_s();
    uint64_t carry_start_sample = 0;
    bool carry_primed = false;
    uint32_t cur_segment_id = 0;
    uint64_t continuity_gen = 0;
    uint64_t latest_sample_end = 0;

    size_t snap_fill = 0;
    uint64_t snap_stage_start = 0;
    bool snap_collecting = false;
    double last_acq_launch_ts = -10.0;
    uint64_t acq_cycle_num = 0;
    int acq_tile_cursor = 0;

    bool rx_clock_anchored = false;
    double rx_clock_offset_s = 0.0;
    bool have_last_sol_xyz = false;
    double last_sol_xyz[3] = { 0.0, 0.0, 0.0 };
    bool pvt_diag_logged = false;
    uint64_t last_pvt_sec = 0;
    int consec_autonomous = 0;
    int consec_timeouts = 0;
    double last_status_ts = 0.0;
    bool ever_aided_state = false;

    /* Amplitude normalization: read_cf32 returns ADC-count floats (u8 - 127.5f),
     * matching recording.c:227 scaling (1/128.0f) for exact C tracker parity. */
    const float amp_scale = 1.0f / 128.0f;

    for (;;) {
        if (g_e1b_live_sig_stop) {
            gnss_rxcap_v1_request_stop(rxcap);
            break;
        }

        gnss_rxcap_v1_meta_t meta;
        memset(&meta, 0, sizeof(meta));
        meta.struct_size = (uint32_t)sizeof(meta);
        meta.abi_version = GNSS_RXCAP_V1_ABI_VERSION;
        size_t req_cap = 0;
        gnss_rxcap_v1_status_t st = gnss_rxcap_v1_read_cf32(
            rxcap, read_iq, blk_cap, &meta, 500, &req_cap);

        if (g_e1b_live_sig_stop) {
            gnss_rxcap_v1_request_stop(rxcap);
            break;
        }

        if (st == GNSS_RXCAP_V1_EOF || st == GNSS_RXCAP_V1_CANCELLED) {
            break;
        }
        if (st == GNSS_RXCAP_V1_TIMEOUT) {
            consec_timeouts++;
            if (consec_timeouts >= 20) { /* 10 s stalled-source watchdog */
                fprintf(stderr, "[E1B-LIVE] Stalled-source watchdog triggered (10 s without USB blocks)\n");
                sum.terminal_rc = -10;
                break;
            }
            continue;
        }
        if (st != GNSS_RXCAP_V1_OK) {
            fprintf(stderr, "[E1B-LIVE] read_cf32 error %d\n", (int)st);
            sum.terminal_rc = (int)st;
            break;
        }
        consec_timeouts = 0;
        if (meta.n_complex == 0) continue;

        double t_blk_start = mono_now_s();
        if (meta.host_arrival_mono_ns > 0) {
            uint64_t now_ns = mono_now_ns();
            if (now_ns >= meta.host_arrival_mono_ns) {
                stat_vec_push(&age_ms_vec, (double)(now_ns - meta.host_arrival_mono_ns) * 1e-6);
            }
        }

        sum.total_blocks_read++;
        sum.total_pairs_read += (uint64_t)meta.n_complex;

        /* 3-Tier Continuity Contract: NEVER splice pre-gap and post-gap samples */
        if (meta.discontinuity_kind == GNSS_RXCAP_V1_DISCONT_UNKNOWN_BREAK ||
            (carry_primed && meta.segment_id != cur_segment_id)) {
            sum.unknown_break_events++;
            continuity_gen++;
            cur_segment_id = meta.segment_id;
            carry_len = 0;
            carry_primed = false;
            snap_collecting = false;
            snap_fill = 0;
            rx_clock_anchored = false;
            have_last_sol_xyz = false;
            memset(last_sol_xyz, 0, sizeof(last_sol_xyz));
            gnss_hatch_bank_reset(&hatch_bank);
            for (int i = 0; i < n_prn_list; i++) {
                if (e1b_channel_is_tracking(&chans[i])) {
                    e1b_channel_idle_start(&chans[i]);
                }
            }
        } else if (meta.discontinuity_kind == GNSS_RXCAP_V1_DISCONT_EXACT_GAP && meta.gap_before_samples > 0) {
            sum.exact_gap_events++;
            sum.exact_gap_pairs += meta.gap_before_samples;
            continuity_gen++;
            carry_len = 0;
            carry_primed = false;
            snap_collecting = false;
            snap_fill = 0;
            have_last_sol_xyz = false;
            memset(last_sol_xyz, 0, sizeof(last_sol_xyz));
            gnss_hatch_bank_reset(&hatch_bank);
            double gap_sec = (double)meta.gap_before_samples / fs;
            for (int i = 0; i < n_prn_list; i++) {
                if (!e1b_channel_is_tracking(&chans[i])) continue;
                if (gap_sec <= opts->max_coast_s) {
                    e1b_channel_coast(&chans[i], meta.gap_before_samples);
                } else {
                    e1b_channel_idle_start(&chans[i]);
                }
            }
        }

        if (!carry_primed) {
            carry_start_sample = meta.first_sample;
            cur_segment_id = meta.segment_id;
            carry_primed = true;
        }

        /* Convert incoming block (scaled once by 1/128.0f) into carry_buf */
        if (carry_len + meta.n_complex > carry_cap) {
            /* Safety guard against oversized reads: drop oldest surplus and account cleanly */
            uint64_t excess = (carry_len + meta.n_complex) - carry_cap;
            sum.downstream_skipped_pairs += excess;
            carry_len = 0;
            carry_start_sample = meta.first_sample;
            continuity_gen++;
            snap_collecting = false;
            snap_fill = 0;
            have_last_sol_xyz = false;
            memset(last_sol_xyz, 0, sizeof(last_sol_xyz));
            gnss_hatch_bank_reset(&hatch_bank);
        }
        Complex_f_t *dst = carry_buf + carry_len;
        for (size_t i = 0; i < meta.n_complex; i++) {
            dst[i] = (read_iq[2u * i] * amp_scale) + (read_iq[2u * i + 1u] * amp_scale) * I;
        }
        carry_len += (uint64_t)meta.n_complex;
        latest_sample_end = meta.first_sample + (uint64_t)meta.n_complex;

        /* Poll completed acquisition handoffs (non-blocking) */
        e1b_handoff_cand_t cands[E1B_LIVE_MAX_PRNS];
        int n_cands = 0;
        bool worker_busy = false;
        bool want_fast = false;
        int fast_prns[E1B_LIVE_MAX_PRNS];
        int n_fast_prns = 0;

        pthread_mutex_lock(&acq_worker.mtx);
        worker_busy = acq_worker.job_running || acq_worker.job_ready;
        if (acq_worker.n_ready > 0) {
            n_cands = acq_worker.n_ready;
            memcpy(cands, acq_worker.ready, (size_t)n_cands * sizeof(e1b_handoff_cand_t));
            acq_worker.n_ready = 0;
        }
        if (acq_worker.want_fast_confirm && !worker_busy) {
            want_fast = true;
            n_fast_prns = acq_worker.n_fast_confirm_prns;
            memcpy(fast_prns, acq_worker.fast_confirm_prns, (size_t)n_fast_prns * sizeof(int));
        }
        pthread_mutex_unlock(&acq_worker.mtx);

        /* Apply sample-referenced handoffs on exact next window boundary */
        int active_count = 0;
        for (int i = 0; i < n_prn_list; i++) {
            if (e1b_channel_is_tracking(&chans[i])) active_count++;
        }
        for (int ci = 0; ci < n_cands; ci++) {
            const e1b_handoff_cand_t *cand = &cands[ci];
            if (active_count >= max_chans) break;
            if (cand->segment_id != cur_segment_id || cand->continuity_gen != continuity_gen) {
                sum.acq_stale_rejected++;
                continue;
            }
            /* Compute exact age to the next 2N window start (carry_start_sample) */
            if (carry_start_sample < cand->snap_start_sample) {
                sum.acq_stale_rejected++;
                continue;
            }
            uint64_t age_samples = carry_start_sample - cand->snap_start_sample;
            double age_s = (double)age_samples / fs;
            if (age_s > opts->max_handoff_age_s) {
                sum.acq_stale_rejected++;
                continue;
            }
            if (age_s * 1000.0 > sum.max_handoff_age_ms) {
                sum.max_handoff_age_ms = age_s * 1000.0;
            }

            /* Find channel slot for this PRN */
            int ch_idx = -1;
            for (int i = 0; i < n_prn_list; i++) {
                if (chans[i].prn == cand->prn) { ch_idx = i; break; }
            }
            if (ch_idx < 0 || e1b_channel_is_tracking(&chans[ch_idx])) continue;

            /* Propagate code offset from snap_start_sample to the window immediately
             * preceding carry_start_sample (because e1b_tracking_process advances
             * by 1 code period before correlating carry_buf[0..2N-1]). */
            int64_t delta_ref = (int64_t)carry_start_sample - (int64_t)code_sp - (int64_t)cand->snap_start_sample;
            double dt_prop = (double)delta_ref / fs;
            double aid = opts->invert_spectrum ? -1.0 : 1.0;
            double rem_mod = fmod((double)delta_ref, (double)code_sp);
            double phase_samp = cand->code_offset_samples
                              - rem_mod
                              - (aid * cand->doppler_hz / E1B_L1_HZ) * dt_prop * fs;
            phase_samp = fmod(phase_samp, (double)code_sp);
            if (phase_samp < 0.0) phase_samp += (double)code_sp;

            double code_off_sec = phase_samp / fs;
            chans[ch_idx].ts_sec = (double)carry_start_sample / fs;
            e1b_channel_tracking_start(&chans[ch_idx], cand->doppler_hz, cand->cn0_dbhz,
                                       code_off_sec, (int)llround(phase_samp));
            /* Restore configured loop filter mode after e1b_tracking_init() */
            chans[ch_idx].trk.loop_filter = (e1b_loop_filter_t)opts->loop_filter;
            if (chans[ch_idx].trk.loop_filter == E1B_LOOP_FILTER_TUSTIN) {
                loop2_filter_init(&chans[ch_idx].trk.pll_tustin, 5.0, 1.0 / sqrt(2.0), 1.0);
                loop2_filter_init(&chans[ch_idx].trk.dll_tustin, 0.5, 1.0 / sqrt(2.0), 1.0);
            }
            sum.acq_confirmed_handoffs++;
            active_count++;
            if (sum.ttfl_s < 0.0) {
                sum.ttfl_s = (double)carry_start_sample / fs;
            }
            if (opts->verbose) {
                fprintf(stderr,
                        "[E1B-LIVE] LOCK E%02d cn0=%.1f pspr=%.2f dopp=%+.1f Hz code=%.1f age=%.1f ms t=%.2f s\n",
                        cand->prn, cand->cn0_dbhz, cand->pspr, cand->doppler_hz,
                        phase_samp, age_s * 1000.0, chans[ch_idx].ts_sec);
            }
        }

        /* Collect contiguous 20 ms snapshot for detached background acquisition.
         * Cold start scans all PRNs once; once tracking is active, tile 8
         * unacquired PRNs per sweep on <=2 background threads so foreground
         * tracking never contends for CPU cores. */
        double cur_stream_ts = (double)latest_sample_end / fs;
        double acq_interval_s = (active_count >= 6)
            ? fmax(3.0, (double)opts->acq_period_ms * 1e-3)
            : ((double)opts->acq_period_ms * 1e-3);
        if (!snap_collecting && !worker_busy && active_count < max_chans &&
            (want_fast || (cur_stream_ts - last_acq_launch_ts) >= acq_interval_s)) {
            snap_collecting = true;
            snap_fill = 0;
            snap_stage_start = meta.first_sample;
        }
        if (snap_collecting) {
            size_t need = acq_worker.snap_len - snap_fill;
            size_t take = (meta.n_complex < need) ? meta.n_complex : need;
            for (size_t i = 0; i < take; i++) {
                snap_stage[snap_fill + i] = (read_iq[2u * i] * amp_scale) +
                                            (read_iq[2u * i + 1u] * amp_scale) * I;
            }
            snap_fill += take;
            if (snap_fill >= acq_worker.snap_len) {
                snap_collecting = false;
                snap_fill = 0;

                /* Select target PRNs (fast-confirm subset, full cold scan, or 8-PRN rotating tile) */
                int targets[E1B_LIVE_MAX_PRNS];
                int n_targets = 0;
                if (want_fast && n_fast_prns > 0) {
                    for (int i = 0; i < n_fast_prns; i++) {
                        int p = fast_prns[i];
                        bool already = false;
                        for (int j = 0; j < n_prn_list; j++) {
                            if (chans[j].prn == p && e1b_channel_is_tracking(&chans[j])) {
                                already = true;
                                break;
                            }
                        }
                        if (!already) targets[n_targets++] = p;
                    }
                } else {
                    int max_tile = (active_count == 0) ? n_prn_list : 6;
                    for (int step = 0; step < n_prn_list && n_targets < max_tile; step++) {
                        int idx = (acq_tile_cursor + step) % n_prn_list;
                        if (!e1b_channel_is_tracking(&chans[idx])) {
                            targets[n_targets++] = chans[idx].prn;
                        }
                    }
                    if (active_count > 0 && n_prn_list > 0) {
                        acq_tile_cursor = (acq_tile_cursor + max_tile) % n_prn_list;
                    }
                }

                if (n_targets > 0) {
                    double locked_dopps[E1B_LIVE_MAX_PRNS];
                    int n_ld = 0;
                    for (int i = 0; i < n_prn_list; i++) {
                        if (e1b_channel_is_tracking(&chans[i])) {
                            locked_dopps[n_ld++] = chans[i].trk.doppler_hz;
                        }
                    }
                    double center_hz = 0.0;
                    double span_hz = acq_worker.doppler_max_hz;
                    if (!want_fast && n_ld >= 2 && (acq_cycle_num % 4u != 0u)) {
                        qsort(locked_dopps, (size_t)n_ld, sizeof(double), cmp_double_asc);
                        double med = locked_dopps[n_ld / 2];
                        center_hz = round(med / 125.0) * 125.0;
                        span_hz = 5500.0;
                    } else if (want_fast && n_ld >= 2) {
                        qsort(locked_dopps, (size_t)n_ld, sizeof(double), cmp_double_asc);
                        center_hz = round(locked_dopps[n_ld / 2] / 125.0) * 125.0;
                        span_hz = 6000.0;
                    }
                    int use_threads = (active_count == 0) ? acq_worker.acq_threads : 1;
                    if (use_threads > acq_worker.acq_threads) use_threads = acq_worker.acq_threads;
                    if (!want_fast) {
                        last_acq_launch_ts = cur_stream_ts;
                        acq_cycle_num++;
                    }

                    pthread_mutex_lock(&acq_worker.mtx);
                    if (!acq_worker.job_running && !acq_worker.job_ready) {
                        memcpy(acq_worker.snap_buf, snap_stage,
                               acq_worker.snap_len * sizeof(Complex_float_t));
                        acq_worker.snap_start_sample = snap_stage_start;
                        acq_worker.snap_segment_id = cur_segment_id;
                        acq_worker.snap_continuity_gen = continuity_gen;
                        acq_worker.snap_ts = cur_stream_ts;
                        acq_worker.search_center_hz = center_hz;
                        acq_worker.search_span_hz = span_hz;
                        acq_worker.search_threads = use_threads;
                        acq_worker.n_target_prns = n_targets;
                        memcpy(acq_worker.target_prns, targets, (size_t)n_targets * sizeof(int));
                        acq_worker.job_ready = true;
                        pthread_cond_signal(&acq_worker.cv);
                    }
                    pthread_mutex_unlock(&acq_worker.mtx);
                }
            }
        }

        /* Dispatch all complete 2N hop-N windows in carry_buf */
        while (carry_len >= (uint64_t)(2 * code_sp)) {
            double win_ts = (double)(carry_start_sample + (uint64_t)code_sp) / fs;
            sum.stream_elapsed_s = win_ts;

            /* Collect active tracking channel indices for tight parallel loop */
            int active_idx[E1B_LIVE_MAX_PRNS];
            int n_act = 0;
            for (int i = 0; i < n_prn_list; i++) {
                if (e1b_channel_is_tracking(&chans[i])) {
                    active_idx[n_act++] = i;
                }
            }

            if (n_act > 0) {
                logger_set_sim_time(win_ts);
#ifdef _OPENMP
                /* AVX2 correlate_peln_auto takes ~0.06 ms/ch/8ms-block: running <=8
                 * channels inline avoids OpenMP barrier wakeup jitter completely. */
                #pragma omp parallel for schedule(static) num_threads(2) if(n_act > 8)
#endif
                for (int a = 0; a < n_act; a++) {
                    E1B_Channel_t *ch = &chans[active_idx[a]];
                    ch->ts_sec = win_ts;
                    e1b_tracking_process(ch, carry_buf);
                }

                /* Update first-word / first-ephemeris timestamps */
                for (int a = 0; a < n_act; a++) {
                    const E1B_Channel_t *ch = &chans[active_idx[a]];
                    if (sum.first_word_s < 0.0 && ch->nav.words_ok > 0) {
                        sum.first_word_s = win_ts;
                    }
                    if (sum.first_eph_s < 0.0 && e1b_ephemeris_is_valid(&ch->nav.eph)) {
                        sum.first_eph_s = win_ts;
                    }
                }
            }

            /* 1 Hz Autonomous Broadcast PVT epoch */
            uint64_t cur_sec = (uint64_t)floor(win_ts + 1e-9);
            if (cur_sec > last_pvt_sec) {
                last_pvt_sec = cur_sec;
                sum.pvt_epochs_attempted++;

                pvt_obs_t obs[MAX_SATS];
                int obs_ch_idx[MAX_SATS];
                memset(obs, 0, sizeof(obs));
                int num_ready = 0;
                double tow_ref = 0.0;
                uint32_t gst_week_anchor = 0;
                bool nequick_found = false;
                double nequick_ai[4] = { 0.0, 0.0, 0.0, 0.0 };
                int nequick_month = 1;
                double nequick_tow = 0.0;
                uint32_t nequick_week = 0;
                bool nequick_applied = false;

                for (int i = 0; i < n_prn_list; i++) {
                    const E1B_Channel_t *c = &chans[i];
                    if (!e1b_channel_is_tracking(c) || !e1b_channel_is_healthy_for_pvt(c)) continue;
                    double t_tx = 0.0; uint32_t wk = 0;
                    if (!sv_t_tx(c, &t_tx, &wk)) continue;
                    if (!e1b_ephemeris_age_acceptable(&c->nav.eph, wk, t_tx)) continue;
                    if (gst_week_anchor == 0 && wk != 0) gst_week_anchor = wk;
                    if (!nequick_found && c->nav.eph.gal_iono_valid) {
                        double ai[3] = { c->nav.eph.ai0, c->nav.eph.ai1, c->nav.eph.ai2 };
                        if (ai[0] != 0.0 || ai[1] != 0.0 || ai[2] != 0.0) {
                            nequick_ai[0] = ai[0];
                            nequick_ai[1] = ai[1];
                            nequick_ai[2] = ai[2];
                            nequick_ai[3] = (double)c->nav.eph.iono_storm;
                            nequick_month = gst_month_from_week_tow(wk, t_tx);
                            nequick_tow = t_tx;
                            nequick_week = wk;
                            nequick_found = true;
                        }
                    }
                    if (num_ready == 0 || t_tx > tow_ref) tow_ref = t_tx;
                    num_ready++;
                }

                bool epoch_solved = false;
                int num_obs = 0;
                int num_used = 0;
                pvt_solution_t sol;
                memset(&sol, 0, sizeof(sol));
                pvt_solve_details_v2_t det;
                memset(&det, 0, sizeof(det));
                det.struct_size = (uint32_t)sizeof(det);
                det.abi_version = PVT_SOLVE_DETAILS_V2_ABI_VERSION;
                double t_rx = 0.0;
                double llh_deg[3] = {0.0, 0.0, 0.0};

                if (num_ready >= 4) {
                    static const double GAL_MEAN_PROP_S = 0.079;
                    if (!rx_clock_anchored ||
                        fabs((rx_clock_offset_s + win_ts) - (tow_ref + GAL_MEAN_PROP_S)) > 0.5) {
                        rx_clock_offset_s = (tow_ref + GAL_MEAN_PROP_S) - win_ts;
                        rx_clock_anchored = true;
                        gnss_hatch_bank_reset(&hatch_bank);
                    }
                    t_rx = rx_clock_offset_s + win_ts;

                    for (int i = 0; i < n_prn_list && num_obs < MAX_SATS; i++) {
                        const E1B_Channel_t *c = &chans[i];
                        if (!e1b_channel_is_tracking(c) || !e1b_channel_is_healthy_for_pvt(c)) continue;
                        double t_tx = 0.0; uint32_t wk = 0;
                        if (!sv_t_tx(c, &t_tx, &wk)) continue;
                        if (!e1b_ephemeris_age_acceptable(&c->nav.eph, wk, t_tx)) continue;

                        gal_satpos_t satpos;
                        if (predict_galileo_satellite_position(t_tx, c->prn, &c->nav.eph, &satpos) != 0) continue;

                        double cn0 = fmin(60.0, fmax(10.0, c->meas.cn0));
                        obs[num_obs].pr = (t_rx - t_tx) * 299792458.0;
                        obs[num_obs].sv_x = satpos.X;
                        obs[num_obs].sv_y = satpos.Y;
                        obs[num_obs].sv_z = satpos.Z;
                        obs[num_obs].sv_dt = satpos.clock_corr;
                        /* Single-frequency E1B uses BGD(E1,E5b) already applied in satpos.clock_corr */
                        obs[num_obs].sv_tgd = 0.0;
                        obs[num_obs].var = pow(10.0, -(cn0 - 45.0) / 10.0);
                        obs[num_obs].is_galileo = true;
                        obs[num_obs].sys = GNSS_SYS_GAL;
                        obs[num_obs].prn = (uint32_t)c->prn;
                        obs[num_obs].carrier_phase_cycles = -c->meas.carrier_cyc;
                        obs[num_obs].doppler_hz = c->meas.doppler_hz;
                        obs[num_obs].wavelength_m = 299792458.0 / E1B_L1_HZ;
                        obs[num_obs].obs_time_s = t_rx;
                        obs[num_obs].has_carrier_phase = true;
                        obs[num_obs].has_doppler = isfinite(c->meas.doppler_hz);

                        if (opts->enable_hatch) {
                            double sigma_c = e1b_carrier_std_from_cn0(
                                c->meas.cn0, 5.0, E1B_E1_CODE_PERIOD, obs[num_obs].wavelength_m);
                            if (sigma_c > 0.0) {
                                gnss_hatch_filter_t *hf = gnss_hatch_bank_get(
                                    &hatch_bank, obs[num_obs].prn, obs[num_obs].wavelength_m);
                                if (hf) gnss_hatch_filter_set_carrier_std(hf, sigma_c);
                            }
                        }
                        obs_ch_idx[num_obs] = i;
                        num_obs++;
                    }

                    if (num_obs >= 4) {
                        /* Autonomous 2-stage WLS solve (ZERO truth seeding):
                         * Stage 1 converges geometry in vacuum from the Earth-surface
                         * sub-satellite centroid (or prior autonomous fix). Stage 2
                         * applies Saastamoinen, exact Annex-F NeQuick-G, Hatch and RAIM. */
                        double seed_xyz[3] = { 0.0, 0.0, 0.0 };
                        bool have_seed = false;
                        if (have_last_sol_xyz) {
                            seed_xyz[0] = last_sol_xyz[0];
                            seed_xyz[1] = last_sol_xyz[1];
                            seed_xyz[2] = last_sol_xyz[2];
                            have_seed = true;
                        } else {
                            double cx = 0.0, cy = 0.0, cz = 0.0;
                            for (int oi = 0; oi < num_obs; oi++) {
                                cx += obs[oi].sv_x;
                                cy += obs[oi].sv_y;
                                cz += obs[oi].sv_z;
                            }
                            double cn = sqrt(cx * cx + cy * cy + cz * cz);
                            if (cn > 1e3) {
                                const double r_earth = 6371000.0;
                                seed_xyz[0] = (cx / cn) * r_earth;
                                seed_xyz[1] = (cy / cn) * r_earth;
                                seed_xyz[2] = (cz / cn) * r_earth;
                                have_seed = true;
                            }
                        }

                        /* Stage 1: vacuum geometric pre-solve (no Hatch mutation). */
                        pvt_solver_set_disable_atmos(false);
                        pvt_solver_set_enable_tropo(false);
                        pvt_solver_set_enable_iono(false);
                        pvt_config_t pre_cfg = PVT_CONFIG_DEFAULT;
                        pre_cfg.init_xyz = have_seed ? seed_xyz : NULL;
                        pre_cfg.max_iterations = 20;
                        pre_cfg.enable_raim = false;
                        pre_cfg.enable_alt_constraint = opts->enable_alt;
                        pre_cfg.target_alt_m = opts->target_alt;
                        pre_cfg.hatch_bank = NULL;
                        pvt_solution_t pre_sol;
                        memset(&pre_sol, 0, sizeof(pre_sol));
                        if (pvt_wls_solve_v2(obs, num_obs, &pre_cfg, &pre_sol, NULL) == 0 &&
                            pre_sol.valid) {
                            seed_xyz[0] = pre_sol.x;
                            seed_xyz[1] = pre_sol.y;
                            seed_xyz[2] = pre_sol.z;
                            have_seed = true;
                        } else if (!pvt_diag_logged) {
                            pvt_diag_logged = true;
                            fprintf(stderr, "[E1B-LIVE] PVT Stage-1 vacuum WLS failed (num_obs=%d t_rx=%.6f):\n",
                                    num_obs, t_rx);
                            for (int oi = 0; oi < num_obs; oi++) {
                                fprintf(stderr, "  E%02u pr=%.2f sv=(%.1f,%.1f,%.1f) dt=%.6e var=%.3f\n",
                                        (unsigned)obs[oi].prn, obs[oi].pr,
                                        obs[oi].sv_x, obs[oi].sv_y, obs[oi].sv_z,
                                        obs[oi].sv_dt, obs[oi].var);
                            }
                        }

                        /* Stage 2 works on a copy so exact NeQuick-G corrections
                         * apply consistently to code and carrier without changing
                         * Stage-1 geometry input or S3 observation indices. */
                        pvt_obs_t stage2_obs[MAX_SATS];
                        memcpy(stage2_obs, obs, (size_t)num_obs * sizeof(stage2_obs[0]));
                        bool exact_iono_applied = false;
                        if (opts->enable_iono && nequick_found && have_seed) {
                            uint32_t iono_week = nequick_week ? nequick_week : gst_week_anchor;
                            if (iono_week != 0u) {
                                Ionoutc_t ion;
                                memset(&ion, 0, sizeof(ion));
                                ion.enable = 1;
                                ion.vflag = 1;
                                for (int k = 0; k < 4; k++) ion.ai[k] = nequick_ai[k];
                                double g_sec = fmod(t_rx, 604800.0);
                                if (g_sec < 0.0) g_sec += 604800.0;
                                int32_t g_week = (int32_t)iono_week + (int32_t)floor(t_rx / 604800.0);
                                galtime_t g = {
                                    .week = g_week,
                                    .sec = g_sec,
                                    .millisec = 0,
                                    .sub_millisec = 0.0
                                };
                                double iono_delay_m[MAX_SATS];
                                if (e1b_live_exact_iono_delays(obs, num_obs, seed_xyz,
                                                               &ion, g, iono_delay_m)) {
                                    for (int oi = 0; oi < num_obs; oi++) {
                                        stage2_obs[oi].pr -= iono_delay_m[oi];
                                        double wl = stage2_obs[oi].wavelength_m > 0.0
                                                  ? stage2_obs[oi].wavelength_m
                                                  : 299792458.0 / 1575.42e6;
                                        stage2_obs[oi].carrier_phase_cycles += iono_delay_m[oi] / wl;
                                    }
                                    exact_iono_applied = true;
                                }
                            }
                        }

                        nequick_applied = opts->enable_iono && nequick_found;
                        if (opts->enable_iono && nequick_found)
                            pvt_solver_set_nequick_params(nequick_ai, nequick_month, nequick_tow);
                        pvt_solver_set_disable_atmos(false);
                        pvt_solver_set_enable_tropo(opts->enable_tropo);
                        pvt_solver_set_enable_iono(opts->enable_iono && nequick_found && !exact_iono_applied);
                        pvt_config_t pvt_cfg = PVT_CONFIG_DEFAULT;
                        if (have_seed) pvt_cfg.init_xyz = seed_xyz;
                        pvt_cfg.max_iterations = 20;
                        pvt_cfg.enable_raim = opts->enable_raim;
                        pvt_cfg.enable_alt_constraint = opts->enable_alt;
                        pvt_cfg.target_alt_m = opts->target_alt;
                        pvt_cfg.hatch_bank = opts->enable_hatch ? &hatch_bank : NULL;
                        if (pvt_wls_solve_v2(stage2_obs, num_obs, &pvt_cfg, &sol, &det) == 0 && sol.valid) {
                            /* Min-WSSE FDE can pick an ill-conditioned subset whose PDOP is far
                             * worse than the all-in-view geometry. Retry the full set with Hatch
                             * values already updated by the first solve (no second Hatch pass). */
                            e1b_pvt_raim_fallback_solve(stage2_obs, num_obs, &pvt_cfg,
                                                        &pre_sol, &sol, &det);
                            last_sol_xyz[0] = sol.x;
                            last_sol_xyz[1] = sol.y;
                            last_sol_xyz[2] = sol.z;
                            have_last_sol_xyz = true;
                            num_used = (det.accepted_count > 0) ? det.accepted_count : (num_obs - sol.raim_excluded_count);
                            if (num_used < 0) num_used = 0;
                            epoch_solved = true;
                            double ecef[3] = { sol.x, sol.y, sol.z };
                            double llh[3] = { 0.0, 0.0, 0.0 };
                            xyz2llh(llh, ecef);
                            llh_deg[0] = llh[0] * (180.0 / M_PI);
                            llh_deg[1] = gnss_normalize_lon_deg(llh[1] * (180.0 / M_PI));
                            llh_deg[2] = llh[2];

                            sum.pvt_fixes_valid++;
                            sum.last_lat_deg = llh_deg[0];
                            sum.last_lon_deg = llh_deg[1];
                            sum.last_alt_m = llh_deg[2];
                            sum.last_pdop = sol.pdop;
                            if (sum.first_fix_s < 0.0) sum.first_fix_s = win_ts;

                            bool is_autonomous = (!opts->enable_alt && !det.alt_constraint_applied && num_used >= 4);
                            if (is_autonomous) {
                                sum.pvt_fixes_autonomous++;
                                consec_autonomous++;
                                if (consec_autonomous > sum.max_consec_autonomous) {
                                    sum.max_consec_autonomous = consec_autonomous;
                                }
                            } else {
                                consec_autonomous = 0;
                            }

                            /* Non-blocking S3 provenance JSONL export (off-thread writer) */
                            if (s3_exp) {
                                gnss_json_obs_v2_t s3_obs[GNSS_JSON_V2_MAX_OBS];
                                memset(s3_obs, 0, sizeof(s3_obs));
                                uint32_t n_s3_obs = 0;
                                int32_t agg_nav_source = GNSS_NAV_SOURCE_UNKNOWN;
                                for (int a = 0; a < det.accepted_count && n_s3_obs < GNSS_JSON_V2_MAX_OBS; a++) {
                                    int oi = det.accepted_orig_idx[a];
                                    if (oi < 0 || oi >= num_obs) continue;
                                    const E1B_Channel_t *ch = &chans[obs_ch_idx[oi]];
                                    bool rf_eph = ch->nav.eph_from_rf &&
                                                  e1b_ephemeris_is_valid(&ch->nav.eph) &&
                                                  ((ch->nav.eph.eph_mask & 0x3Eu) == 0x3Eu) &&
                                                  (ch->nav.crc_ok > 0);
                                    int32_t obs_src = rf_eph ? GNSS_NAV_SOURCE_SAME_SESSION_RF
                                                             : GNSS_NAV_SOURCE_EXTERNAL_RINEX;
                                    if (n_s3_obs == 0) {
                                        agg_nav_source = obs_src;
                                    } else if (agg_nav_source != obs_src) {
                                        agg_nav_source = GNSS_NAV_SOURCE_MIXED;
                                    }
                                    double age_s = t_rx - ch->nav.eph.toe.sec;
                                    while (age_s > 302400.0) age_s -= 604800.0;
                                    while (age_s < -302400.0) age_s += 604800.0;

                                    gnss_json_obs_v2_t *so = &s3_obs[n_s3_obs++];
                                    so->struct_size      = (uint32_t)sizeof(*so);
                                    so->abi_version      = GNSS_JSON_OBS_V2_ABI_VERSION;
                                    so->constellation    = GNSS_SYS_GAL;
                                    so->sat_id           = (int32_t)obs[oi].prn;
                                    so->signal_id        = 7; /* Galileo E1-B */
                                    so->freq_channel_k   = 0;
                                    so->orig_row_idx     = oi;
                                    so->nav_source       = obs_src;
                                    so->iod              = rf_eph
                                                         ? ((ch->nav.committed_iodnav >= 0) ? ch->nav.committed_iodnav : (int32_t)ch->nav.eph.iode)
                                                         : (int32_t)ch->nav.eph.iode;
                                    so->nav_age_s        = isfinite(age_s) ? age_s : NAN;
                                    so->healthy          = e1b_channel_is_healthy_for_pvt(ch) ? 1u : 0u;
                                    so->crc_valid        = rf_eph ? 1u : 0u;
                                    so->nav_check_type   = rf_eph ? GNSS_NAV_CHECK_CRC24Q : GNSS_NAV_CHECK_NONE;
                                    so->nav_check_passed = rf_eph ? 1u : 0u;
                                    so->osnma_state      = ch->nav.osnma.authenticated ? GNSS_OSNMA_AUTHENTICATED
                                                         : (ch->nav.osnma.osnma_active ? GNSS_OSNMA_AUTH_PENDING
                                                                                       : GNSS_OSNMA_UNAVAILABLE);
                                    so->nav_arrival_s    = rf_eph ? ch->nav.eph_arrival_s : NAN;
                                    so->osnma_auth_s     = NAN;
                                }

                                uint32_t aiding_flags = (opts->enable_alt || det.alt_constraint_applied)
                                                      ? GNSS_AIDING_ALTITUDE : GNSS_AIDING_NONE;
                                if (aiding_flags != GNSS_AIDING_NONE) {
                                    ever_aided_state = true;
                                }

                                gnss_json_fix_v2_t s3_fix;
                                memset(&s3_fix, 0, sizeof(s3_fix));
                                s3_fix.struct_size           = (uint32_t)sizeof(s3_fix);
                                s3_fix.abi_version           = GNSS_JSON_FIX_V2_ABI_VERSION;
                                s3_fix.sample_epoch          = carry_start_sample + (uint64_t)code_sp;
                                s3_fix.tow_s                 = win_ts;
                                s3_fix.lat_deg               = llh_deg[0];
                                s3_fix.lon_deg               = llh_deg[1];
                                s3_fix.alt_m                 = llh_deg[2];
                                s3_fix.ecef[0]               = sol.x;
                                s3_fix.ecef[1]               = sol.y;
                                s3_fix.ecef[2]               = sol.z;
                                s3_fix.clk_bias_s            = sol.dt;
                                s3_fix.pdop                  = sol.pdop;
                                s3_fix.hdop                  = sol.hdop;
                                s3_fix.vdop                  = sol.vdop;
                                s3_fix.wsse                  = sol.wsse;
                                s3_fix.hpl_m                 = sol.hpl_m;
                                s3_fix.vpl_m                 = sol.vpl_m;
                                s3_fix.pl_available          = det.pl_available;
                                s3_fix.pl_unavailable_reason = det.pl_unavailable_reason;
                                s3_fix.ifb_policy            = det.ifb_policy;
                                s3_fix.effective_dof         = det.effective_dof;
                                s3_fix.raim_alert            = sol.raim_alert ? 1u : 0u;
                                s3_fix.raim_excluded_count   = det.rejected_raim_count;
                                s3_fix.validity              = GNSS_FIX_VALIDITY_VALID;
                                s3_fix.nav_source            = agg_nav_source;
                                s3_fix.estimator             = det.smoothing_applied ? GNSS_ESTIMATOR_HATCH_WLS : GNSS_ESTIMATOR_WLS;
                                s3_fix.smoothing_applied     = det.smoothing_applied ? GNSS_SMOOTHING_HATCH : GNSS_SMOOTHING_NONE;
                                s3_fix.input_mode            = (sum.rx_info.backend == GNSS_RXCAP_V1_BACKEND_FILE ||
                                                                sum.rx_info.backend == GNSS_RXCAP_V1_BACKEND_FAKE)
                                                             ? GNSS_INPUT_MODE_FILE_REPLAY : GNSS_INPUT_MODE_NATIVE_USB;
                                s3_fix.aiding_flags          = aiding_flags;
                                s3_fix.ever_aided            = ever_aided_state ? 1u : 0u;
                                s3_fix.membership_known      = 1u;
                                s3_fix.obs                   = s3_obs;
                                s3_fix.obs_count             = n_s3_obs;
                                s3_fix.obs_stride            = (uint32_t)sizeof(s3_obs[0]);
                                gnss_recv_json_v2_push_fix(s3_exp, &s3_fix);
                            }

                            /* External-only truth scoring (never seeds solver!) */
                            if (opts->has_truth) {
                                double dx = sol.x - truth_xyz[0];
                                double dy = sol.y - truth_xyz[1];
                                double dz = sol.z - truth_xyz[2];
                                double err3d = sqrt(dx*dx + dy*dy + dz*dz);
                                double sl = sin(truth_lat_rad), cl = cos(truth_lat_rad);
                                double sn = sin(truth_lon_rad), cn = cos(truth_lon_rad);
                                double de = -sn * dx + cn * dy;
                                double dn = -sl * cn * dx - sl * sn * dy + cl * dz;
                                double err2d = sqrt(de*de + dn*dn);
                                stat_vec_push(&err2d_vec, err2d);
                                stat_vec_push(&err3d_vec, err3d);
                            }
                        } else {
                            if (!pvt_diag_logged) {
                                pvt_diag_logged = true;
                                fprintf(stderr, "[E1B-LIVE] PVT Stage-2 WLS failed (num_obs=%d have_seed=%d seed=(%.1f,%.1f,%.1f))\n",
                                        num_obs, (int)have_seed, seed_xyz[0], seed_xyz[1], seed_xyz[2]);
                            }
                            have_last_sol_xyz = false;
                            consec_autonomous = 0;
                        }
                    } else {
                        consec_autonomous = 0;
                    }
                } else {
                    consec_autonomous = 0;
                }

                /* Stream every 1 Hz epoch (including failed/insufficient epochs) to JSONL */
                if (jsonl_fp) {
                    fprintf(jsonl_fp,
                            "{\"t_s\":%.3f,\"valid\":%s,\"aiding\":\"%s\",\"gst_week\":%u,\"t_rx\":%.3f,"
                            "\"sats_in\":%d,\"sats_used\":%d,\"raim_excl\":%d,\"raim_alert\":%s,\"wsse\":%.3f,"
                            "\"nequick\":%s,\"lat\":%.8f,\"lon\":%.8f,\"alt\":%.3f,\"pdop\":%.2f,\"clk_bias_s\":%.9e,\"used_prns\":[",
                            win_ts, epoch_solved ? "true" : "false",
                            opts->enable_alt ? "height-aided" : "autonomous",
                            (unsigned)gst_week_anchor, t_rx,
                            num_obs, num_used, sol.raim_excluded_count,
                            sol.raim_alert ? "true" : "false", sol.wsse,
                            nequick_applied ? "true" : "false",
                            llh_deg[0], llh_deg[1], llh_deg[2], sol.pdop, sol.dt);
                    bool first_p = true;
                    for (int oi = 0; oi < num_obs; oi++) {
                        if (epoch_solved && oi < PVT_MAX_MEMBERSHIP_OBS &&
                            (det.accepted_mask & (1ULL << oi)) == 0ULL) continue;
                        const E1B_Channel_t *c = &chans[obs_ch_idx[oi]];
                        fprintf(jsonl_fp, "%s{\"prn\":%u,\"iodnav\":%u}",
                                first_p ? "" : ",", (unsigned)obs[oi].prn, (unsigned)c->nav.eph.iode);
                        first_p = false;
                    }
                    fprintf(jsonl_fp, "]}\n");
                }

                if (win_ts - last_status_ts >= 5.0 || (epoch_solved && sum.pvt_fixes_valid <= 3)) {
                    last_status_ts = win_ts;
                    int eph_cnt = 0;
                    unsigned long words_tot = 0;
                    for (int i = 0; i < n_prn_list; i++) {
                        words_tot += chans[i].nav.words_ok;
                        if (e1b_ephemeris_is_valid(&chans[i].nav.eph)) eph_cnt++;
                    }
                    fprintf(stderr,
                            "[E1B-LIVE] t=%5.1fs trk=%2d words=%4lu eph=%2d fixes=%3d(auto=%3d) "
                            "pos=(%.6f, %.6f, %.1fm) pdop=%.2f\n",
                            win_ts, n_act, words_tot, eph_cnt, sum.pvt_fixes_valid,
                            sum.pvt_fixes_autonomous, sum.last_lat_deg, sum.last_lon_deg,
                            sum.last_alt_m, sum.last_pdop);
                }
            }

            /* Advance sliding window by N = code_sp */
            carry_len -= (uint64_t)code_sp;
            if (carry_len > 0) {
                memmove(carry_buf, carry_buf + code_sp, (size_t)carry_len * sizeof(Complex_f_t));
            }
            carry_start_sample += (uint64_t)code_sp;
            sum.total_periods_processed++;
        }

        double svc_ms = (mono_now_s() - t_blk_start) * 1000.0;
        stat_vec_push(&svc_ms_vec, svc_ms);
        if (svc_ms > 8.0) sum.deadline_misses_8ms++;

        if (opts->duration_s > 0.0 && sum.stream_elapsed_s >= opts->duration_s) {
            gnss_rxcap_v1_request_stop(rxcap);
            break;
        }
    }

cleanup:
    sum.wall_elapsed_s = mono_now_s() - t_wall_start;
    sum.trailing_fragment_pairs = carry_len;

    acq_worker_stop_and_free(&acq_worker);

    /* Fetch final capture stats BEFORE void close() */
    memset(&sum.rx_stats, 0, sizeof(sum.rx_stats));
    sum.rx_stats.struct_size = (uint32_t)sizeof(sum.rx_stats);
    sum.rx_stats.abi_version = GNSS_RXCAP_V1_ABI_VERSION;
    gnss_rxcap_v1_stats(rxcap, &sum.rx_stats);

    sigaction(SIGINT, &sa_old_int, NULL);
    sigaction(SIGTERM, &sa_old_term, NULL);

    if (s3_exp) {
        gnss_recv_json_v2_stats_t s3_st;
        memset(&s3_st, 0, sizeof(s3_st));
        if (gnss_recv_json_v2_close(s3_exp, &s3_st) != 0 || !s3_st.receipt_complete) {
            fprintf(stderr, "[E1B-LIVE] S3 JSONL exporter incomplete (lost=%llu, errs=%llu)\n",
                    (unsigned long long)s3_st.lost_events,
                    (unsigned long long)s3_st.sink_errors);
            sum.s3_receipt_complete = false;
            if (sum.terminal_rc == 0) sum.terminal_rc = -11;
        }
        s3_exp = NULL;
    }

    if (owns_rxcap) {
        gnss_rxcap_v1_close(rxcap);
    }

    /* Finalize acquisition, navigation, latency, RSS, and external truth stats */
    sum.acq_sweeps_run = acq_worker.sweeps_run;
    sum.acq_candidates_found = acq_worker.candidates_found;
    sum.last_acq_sweep_ms = acq_worker.last_sweep_ms;
    sum.max_acq_sweep_ms = acq_worker.max_sweep_ms;

    sum.block_service_p50_ms = stat_vec_percentile(&svc_ms_vec, 50.0);
    sum.block_service_p95_ms = stat_vec_percentile(&svc_ms_vec, 95.0);
    sum.block_service_p99_ms = stat_vec_percentile(&svc_ms_vec, 99.0);
    sum.block_service_max_ms = svc_ms_vec.max_val;
    sum.queued_age_p99_ms = stat_vec_percentile(&age_ms_vec, 99.0);
    sum.queued_age_max_ms = age_ms_vec.max_val;
    sum.peak_rss_mib = current_peak_rss_mib();

    for (int i = 0; i < n_prn_list; i++) {
        const E1B_Channel_t *c = &chans[i];
        if (c->locks > 0) sum.svs_acquired++;
        if (e1b_channel_is_tracking(c)) sum.svs_tracked_final++;
        if (c->nav.words_ok > 0) sum.svs_with_words++;
        if (e1b_ephemeris_is_valid(&c->nav.eph)) sum.svs_with_eph++;
        sum.total_words_ok += c->nav.words_ok;
        sum.total_crc_attempts += c->nav.crc_attempts;
        sum.total_crc_ok += c->nav.crc_ok;
        sum.total_crc_fail += c->nav.crc_fail;
    }

    if (opts->has_truth && err2d_vec.count > 0) {
        sum.truth_evaluated = true;
        sum.mean_2d_err_m = err2d_vec.sum / (double)err2d_vec.count;
        sum.median_2d_err_m = stat_vec_percentile(&err2d_vec, 50.0);
        sum.p95_2d_err_m = stat_vec_percentile(&err2d_vec, 95.0);
        sum.mean_3d_err_m = err3d_vec.sum / (double)err3d_vec.count;
        sum.p95_3d_err_m = stat_vec_percentile(&err3d_vec, 95.0);
        double limit = (opts->max_pos_error_m > 0.0) ? opts->max_pos_error_m : 30.0;
        sum.truth_pass = (sum.median_2d_err_m <= limit && sum.mean_3d_err_m <= limit);
    }

    fprintf(stderr,
            "\n===== E1B Native Zero-Cache Live Summary =====\n"
            "  Stream: %.2f s (wall %.2f s) | Pairs=%llu | Periods=%llu | Tail=%llu | Drops=%llu | Rec=%llu\n"
            "  Perf  : p50=%.3f ms p95=%.3f ms p99=%.3f ms max=%.3f ms (8ms misses=%llu) | Age p99=%.2f ms | RSS=%.2f MiB\n"
            "  Acq   : sweeps=%llu cands=%llu handoffs=%llu stale=%llu | sweep_max=%.1f ms | handoff_age_max=%.1f ms\n"
            "  Nav   : SVs acq=%d trk=%d words=%llu (crc %llu/%llu) eph=%d | fixes=%d (auto=%d, max_consec=%d)\n",
            sum.stream_elapsed_s, sum.wall_elapsed_s,
            (unsigned long long)sum.total_pairs_read, (unsigned long long)sum.total_periods_processed,
            (unsigned long long)sum.trailing_fragment_pairs,
            (unsigned long long)sum.rx_stats.host_dropped_pairs,
            (unsigned long long)sum.rx_stats.recorded_pairs,
            sum.block_service_p50_ms, sum.block_service_p95_ms, sum.block_service_p99_ms,
            sum.block_service_max_ms, (unsigned long long)sum.deadline_misses_8ms,
            sum.queued_age_p99_ms, sum.peak_rss_mib,
            (unsigned long long)sum.acq_sweeps_run, (unsigned long long)sum.acq_candidates_found,
            (unsigned long long)sum.acq_confirmed_handoffs, (unsigned long long)sum.acq_stale_rejected,
            sum.max_acq_sweep_ms, sum.max_handoff_age_ms,
            sum.svs_acquired, sum.svs_tracked_final,
            (unsigned long long)sum.total_words_ok, (unsigned long long)sum.total_crc_ok,
            (unsigned long long)sum.total_crc_attempts, sum.svs_with_eph,
            sum.pvt_fixes_valid, sum.pvt_fixes_autonomous, sum.max_consec_autonomous);
    if (sum.truth_evaluated) {
        fprintf(stderr,
                "  Truth : median_2D=%.2f m mean_2D=%.2f m p95_2D=%.2f m | mean_3D=%.2f m p95_3D=%.2f m -> %s\n",
                sum.median_2d_err_m, sum.mean_2d_err_m, sum.p95_2d_err_m,
                sum.mean_3d_err_m, sum.p95_3d_err_m, sum.truth_pass ? "PASS" : "FAIL");
    }

    if (opts->json_out_path && opts->json_out_path[0] != '\0') {
        if (strcmp(opts->json_out_path, "-") == 0) {
            write_live_json_summary(stdout, opts, &sum, chans, n_prn_list);
        } else {
            FILE *jf = fopen(opts->json_out_path, "w");
            if (jf) {
                write_live_json_summary(jf, opts, &sum, chans, n_prn_list);
                fclose(jf);
            } else {
                fprintf(stderr, "[E1B-LIVE] Failed to open JSON output '%s'\n", opts->json_out_path);
            }
        }
    }

    if (jsonl_fp) fclose(jsonl_fp);
    stat_vec_free(&svc_ms_vec);
    stat_vec_free(&age_ms_vec);
    stat_vec_free(&err2d_vec);
    stat_vec_free(&err3d_vec);
    free(read_iq);
    free(carry_buf);
    free(snap_stage);
    for (int i = 0; i < n_prn_list; i++) e1b_channel_free(&chans[i]);
    free(chans);

    e1b_live_restore_solver_globals(saved_disable_atmos, saved_enable_tropo,
                                    saved_enable_iono, saved_enable_tgd);

    if (out_summary) *out_summary = sum;
    return sum.terminal_rc;
}
