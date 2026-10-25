/*
 * test_acq_false_lock — acquisition must not admit a channel that has no
 * signal behind it.
 *
 * Motivated by a measured false alarm: a capture with *zero* transmitted
 * satellites (libgnss-gen-e1b -m 95, so the allocation log reads "0 visible
 * satellites"; the file is noise + AGC only) still ended a 10 s, 36-PRN sweep
 * with E22 reporting TRCK at 35.2 dB-Hz.
 *
 * Why that is expected behaviour of the current gate rather than a fluke: the
 * admission rule is (cn0 >= 35.0 && pspr >= 1.2), and `cn0` here is not a C/N0
 * measurement but the detection statistic 10*log10(pnr - 1) - 10*log10(T),
 * where pnr is the largest cell of the 2D surface divided by the MEAN of all
 * cells outside the peak's own footprint. With a 4 ms primary period at
 * 2.484 MHz the grid is 480 Doppler bins x 9936 code samples = 4.77M cells
 * (~4e5 effectively independent after Doppler/code correlation), so a
 * noise-only surface already has an expected max/mean of about
 * ln(N_eff) + 0.577 ~= 13.5 - and 35.0 dB-Hz asks for pnr >= 13.6. The
 * threshold therefore sits on top of the pure-noise distribution, leaving the
 * second-peak ratio as the only working guard, and pspr >= 1.2 is a low bar
 * for a noise surface whose top two cells are close but not equal.
 *
 * Two cases, both deterministic (fixed seed; every PRN sees the identical
 * noise stream, so a lock is attributable to the PRN's replica and nothing
 * else):
 *
 *   CONTROL - one real E1-B PRN 12 BOC(1,1) carrier buried in that noise must
 *             still be acquired. Without it the test could be satisfied by
 *             making acquisition never fire.
 *   NOISE   - the same stream with the carrier removed: no channel may be
 *             admitted. Red until a decision demands more than a single
 *             dwell's peak.
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "channel.h"
#include "signal.h"
#include "constants.h"

#define TEST_FS      2484000.0
#define TEST_FI      0.0
#define TEST_DUR_S   4.0
#define N_PRN        36
#define NOISE_SIGMA  1.0
#define CTRL_PRN     12
#define CTRL_AMP     1.0
#define CTRL_DOPP    (-800.0)
#define CTRL_OFF_CHIPS (0.37 * (double)E1B_E1_CODE_LEN)
#define T_ACQ_S      0.01       /* acquisition.c: dwell length before a decision */

static uint64_t g_rng;

static void rng_seed(uint64_t s) { g_rng = s ? s : 1u; }

static double urand(void)
{
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (double)(g_rng >> 11) / (double)(1ULL << 53);
}

static double gauss(void)
{
    double u1 = urand(), u2 = urand();
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

static void fill_window(Complex_f_t *w, int code_sp, long k, double amp,
                        double doppler, const e1b_signal_e1b_t *sig)
{
    const double t0 = (double)k * (double)code_sp / TEST_FS;
    const double subchip_rate = E1B_E1_SUBCHIP_RATE * (1.0 + doppler / E1B_L1_HZ);
    for (int n = 0; n < code_sp; n++) {
        double t = t0 + (double)n / TEST_FS;
        double re = NOISE_SIGMA * gauss();
        double im = NOISE_SIGMA * gauss();
        if (amp > 0.0) {
            long idx = (long)floor(subchip_rate * t + CTRL_OFF_CHIPS) % E1B_E1_CODE_LEN;
            if (idx < 0) idx += E1B_E1_CODE_LEN;
            double c = (double)sig->code[idx];
            double ph = 2.0 * M_PI * (TEST_FI + doppler) * t;
            re += amp * c * cos(ph);
            im += amp * c * sin(ph);
        }
        w[n] = e1b_cf((float)re, (float)im);
    }
}

typedef struct {
    int    admitted;      /* ever entered E1B_ST_TRACK                      */
    double ts;            /* stream time of that admission                  */
    double cn0, pspr, pnr;/* the dwell statistics that decided it           */
} admission_t;

static admission_t run_prn(int prn, long periods, int code_sp, int with_signal,
                           const e1b_signal_e1b_t *sig)
{
    admission_t a = { 0, 0.0, 0.0, 0.0, 0.0 };
    /* e1b_channel_process takes a two-period window: the previous period in
     * the first half, the one just read in the second.  Allocating one period
     * here made acquisition_proc read past the end of the allocation, which is
     * how this test reported pnr=inf once acquisition started honouring the
     * two-period contract it was always documented to have. */
    Complex_f_t *w = (Complex_f_t *)malloc((size_t)code_sp * 2 * sizeof *w);
    if (!w) { fprintf(stderr, "alloc FAIL\n"); exit(2); }

    E1B_Channel_t ch;
    if (e1b_channel_init(&ch, prn, TEST_FS, TEST_FI, false, false, 0) != 0) {
        fprintf(stderr, "channel init FAIL (prn %d)\n", prn);
        free(w);
        exit(2);
    }
    e1b_channel_admit_acquisition(&ch);

    /* Reseed per PRN: identical input stream for every replica. */
    rng_seed(0x5deece66dULL);
    for (long k = 0; k < periods; k++) {
        fill_window(w + code_sp, code_sp, k, with_signal ? CTRL_AMP : 0.0,
                    with_signal ? CTRL_DOPP : 0.0, sig);
        if (k == 0)
            memcpy(w, w + code_sp, (size_t)code_sp * sizeof *w);
        double ts = (double)(k + 1) * (double)code_sp / TEST_FS;
        e1b_channel_process(&ch, w, ts);
        if (!a.admitted && e1b_channel_is_tracking(&ch)) {
            a.admitted = 1;
            a.ts   = ts;
            a.cn0  = ch.acq.cn0;
            a.pspr = ch.acq.pspr;
            a.pnr  = ch.acq.pnr;
        }
        if (e1b_channel_wants_acq(&ch)) e1b_channel_admit_acquisition(&ch);
        /* Roll: the period just consumed becomes the window's history half. */
        memcpy(w, w + code_sp, (size_t)code_sp * sizeof *w);
    }

    e1b_channel_free(&ch);
    free(w);
    return a;
}

int main(void)
{
    const int  code_sp = (int)llround(TEST_FS * E1B_E1_CODE_PERIOD);
    const long periods = (long)(TEST_DUR_S / E1B_E1_CODE_PERIOD);
    const int  dwell_periods = (int)ceil(T_ACQ_S / E1B_E1_CODE_PERIOD);
    int ok = 1;

    printf("acq false-lock gate: fs=%.3f MHz period=%.1f ms code_sp=%d "
           "grid=%dx%d cells=%.2fM dwell=%d periods\n",
           TEST_FS / 1e6, E1B_E1_CODE_PERIOD * 1e3, code_sp,
           E1B_DOPPLER_SPREAD_BINS, code_sp,
           (double)E1B_DOPPLER_SPREAD_BINS * code_sp / 1e6, dwell_periods);
    printf("  35.0 dB-Hz lock threshold == pnr >= %.2f (peak over surface mean)\n",
           1.0 + pow(10.0, (35.0 + 10.0 * log10(E1B_E1_CODE_PERIOD)) / 10.0));

    /* ---- CONTROL: one real carrier must still be acquired ---- */
    e1b_signal_e1b_t sig;
    if (e1b_signal_e1b_init(&sig, CTRL_PRN) != 0) {
        printf("signal init FAIL\n");
        return 1;
    }

    int control_locked = 0, control_ghosts = 0;
    for (int prn = 1; prn <= N_PRN; prn++) {
        admission_t a = run_prn(prn, periods, code_sp, 1, &sig);
        if (!a.admitted) continue;
        if (prn == CTRL_PRN) {
            control_locked = 1;
            printf("  control PRN %2d admitted at %.3f s (cn0 %.1f pspr %.2f pnr %.1f)\n",
                   prn, a.ts, a.cn0, a.pspr, a.pnr);
        } else {
            control_ghosts++;
            printf("  ghost   PRN %2d admitted at %.3f s (cn0 %.1f pspr %.2f pnr %.1f)\n",
                   prn, a.ts, a.cn0, a.pspr, a.pnr);
        }
    }
    if (!control_locked) {
        printf("  FAIL: control PRN %d never acquired - the test's own premise is broken\n",
               CTRL_PRN);
        ok = 0;
    }

    /* ---- NOISE: with the carrier removed, nothing may be admitted ---- */
    int false_admissions = 0;
    for (int prn = 1; prn <= N_PRN; prn++) {
        admission_t a = run_prn(prn, periods, code_sp, 0, NULL);
        if (!a.admitted) continue;
        false_admissions++;
        printf("  FALSE ADMISSION PRN %2d at %.3f s (cn0 %.1f dB-Hz pspr %.2f pnr %.1f)\n",
               prn, a.ts, a.cn0, a.pspr, a.pnr);
    }

    printf("\n== control %s, %d unrequested channel(s) admitted; "
           "noise-only: %d/%d admitted ==\n",
           control_locked ? "acquired" : "MISSED", control_ghosts,
           false_admissions, N_PRN);
    if (false_admissions > 0) {
        printf("  FAIL: acquisition admitted channels with no signal on air\n");
        ok = 0;
    }
    printf("== %s ==\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
