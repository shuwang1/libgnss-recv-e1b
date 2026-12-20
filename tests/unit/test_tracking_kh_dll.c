/**
 * @file test_tracking_kh_dll.c
 * @brief F05 regression tests: K&H 2nd-order DLL history persistence.
 *
 * The KH DLL branch of run_dll() used to feed dll_2nd_order_nco() with
 * { 0.0f, err_code } — a permanently zero previous sample collapses the
 * documented 2nd-order bilinear filter
 *
 *   nco = wn^2*T*curr + sqrt(2)*wn*(curr - prev),  wn = bw/0.53
 *
 * to a proportional-only update: the derivative action is lost and the
 * closed-loop recurrence changes from err[k+1] = a*err[k] + b*err[k-1]
 * (two modes, memory of the previous sample) to err[k+1] = a*err[k].
 * The fix persists the previous code error in E1B_Tracking_t.err_code_prev_kh.
 *
 * The KH path is CLI-unreachable (loop-filter selector not wired), so these
 * tests drive it directly:
 *   1. filter-level formula + history dependence (direct shared-filter call),
 *   2. closed-loop step response matches the documented two-mode recurrence
 *      (closed form), and differs from the zero-history bug dynamics,
 *   3. e1b_tracking_init() resets the history field,
 *   4. the real tracking KH branch on a synthetic E1-B signal: a code-phase
 *      step produces non-zero persisted history and drives code_off_sec
 *      toward the new alignment.
 */

#include "unity.h"
#include "channel.h"
#include "tracking.h"
#include "signal.h"
#include "constants.h"
#include "dsp.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

void setUp(void) {}
void tearDown(void) {}

/* --- deterministic noise (same splitmix64 as test_half_rate_guard) --- */
static uint64_t rng = 0x9e3779b97f4a7c15ULL;
static double urand(void)
{
    uint64_t z = (rng += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return (double)((z ^ (z >> 31)) >> 11) * (1.0 / 9007199254740992.0);
}
static double gauss(void)
{
    double u1 = urand(), u2 = urand();
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

/* 1. Filter contract: documented formula, and the output MUST depend on the
 *    previous sample (the bug pinned it to 0). */
void test_kh_dll_filter_formula_and_history(void)
{
    DLL_Config_t cfg = { .T = 0.008f, .bw = 0.5f };
    const float wn = cfg.bw / 0.53f;
    const float curr = 1.0e-7f, prev = 0.4e-7f;

    float expect = wn * wn * cfg.T * curr + sqrtf(2.0f) * wn * (curr - prev);
    float arr[2] = { prev, curr };
    float got = dll_2nd_order_nco(&cfg, arr);
    TEST_ASSERT_FLOAT_WITHIN(1e-12f, expect, got);

    /* Zeroing the previous sample changes the output by sqrt(2)*wn*prev. */
    float arr0[2] = { 0.0f, curr };
    float got0 = dll_2nd_order_nco(&cfg, arr0);
    TEST_ASSERT_FLOAT_WITHIN(1e-12f, sqrtf(2.0f) * wn * prev, got0 - got);
    TEST_ASSERT_TRUE(fabsf(got0 - got) > 1e-9f);
}

/* 2. Closed-loop step response of the KH DLL update rule exactly as run_dll
 *    applies it: code_off -= dll_2nd_order_nco([prev, curr]) * t_u, with
 *    curr = residual code-phase error. With persisted history the error
 *    follows err[k+1] = a*err[k] + b*err[k-1], whose closed form is a sum of
 *    two real modes (this discrete structure is overdamped: a slow mode
 *    lambda1 ~ 1 and a fast alternating mode lambda2 ~ -b). With the bug
 *    (prev pinned to 0) the recurrence degenerates to err[k+1] = a*err[k].
 *    The two trajectories must differ, and the persisted-history one must
 *    match the documented closed form. */
void test_kh_dll_step_response(void)
{
    DLL_Config_t cfg = { .T = 0.008f, .bw = 0.5f };
    const double t_u = 0.008;
    const double step = 1.0e-7;   /* code-phase step (s) */
    const int N = 3000;

    const double wn = (double)cfg.bw / 0.53;
    const double a = 1.0 - wn * wn * t_u * t_u - sqrt(2.0) * wn * t_u;
    const double b = sqrt(2.0) * wn * t_u;
    const double disc = sqrt(a * a + 4.0 * b);
    const double lam1 = (a + disc) / 2.0;
    const double lam2 = (a - disc) / 2.0;
    /* err[0] = step, err[1] = a*step (first update sees prev = 0). */
    const double A = step * (a - lam2) / (lam1 - lam2);
    const double B = step - A;
    const double expect_N = A * pow(lam1, N) + B * pow(lam2, N);

    /* Persisted history (the fix). */
    double err = step, prev = 0.0;
    for (int k = 0; k < N; k++) {
        float arr[2] = { (float)prev, (float)err };
        double adj = dll_2nd_order_nco(&cfg, arr);
        prev = err;
        err -= adj * t_u;
    }
    TEST_ASSERT_DOUBLE_WITHIN(0.01 * step, expect_N, err);
    TEST_ASSERT_TRUE(err > 0.5 * step);   /* slow mode retains memory */

    /* Bug dynamics: previous sample stuck at 0 -> err[k] = a^k * step. */
    double err0 = step;
    for (int k = 0; k < N; k++) {
        float arr[2] = { 0.0f, (float)err0 };
        double adj = dll_2nd_order_nco(&cfg, arr);
        err0 -= adj * t_u;
    }
    TEST_ASSERT_DOUBLE_WITHIN(1e-6 * step, step * pow(a, N), err0);
    TEST_ASSERT_TRUE(err0 < 1e-6 * step);
    TEST_ASSERT_TRUE(err - err0 > 0.5 * step);   /* histories diverge */
}

/* 3. Fresh-lock reset clears the persisted history. */
void test_kh_dll_history_reset_on_init(void)
{
    E1B_Channel_t ch;
    TEST_ASSERT_EQUAL_INT(0, e1b_channel_init(&ch, 12, 4.092e6, 0.0, false, false, 0));
    ch.trk.err_code_prev_kh = 1.23e-7;
    e1b_tracking_init(&ch.trk);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, ch.trk.err_code_prev_kh);
    e1b_channel_free(&ch);
}

/* 4. Real KH tracking branch: lock a clean synthetic PRN12 signal, switch
 *    the channel to the KH loop filter, inject a +0.2 sub-chip code-phase
 *    step, and require (a) non-zero persisted DLL history during the
 *    transient and (b) code_off_sec moving toward the new alignment.
 *    Doppler is 0 so carrier aiding adds no code_off drift.
 *
 *    Synthesis note: fs = 2 samples/sub-chip, so the piecewise-constant
 *    waveform only changes when a phase shift moves a sub-chip transition
 *    across a sample instant. The initial fractional offset (0.35) is chosen
 *    so the +0.2 step crosses the 0.5 boundary on odd samples — a smaller
 *    offset would leave the sampled waveform bit-identical. */
void test_kh_dll_receiver_step(void)
{
    const double fs = 4.092e6, fi = 0.0, doppler = 0.0;
    const int prn = 12;
    const double amp = 1.0, noise_sigma = 0.1;
    const double delta_chips = 0.2;   /* sub-chip step (within DLL lin. range) */
    const double delta_sec = delta_chips * E1B_E1_CODE_PERIOD / E1B_E1_CODE_LEN;
    double code_off_chips = 0.37 * E1B_E1_CODE_LEN + 0.35;

    e1b_signal_e1b_t sig;
    TEST_ASSERT_EQUAL_INT(0, e1b_signal_e1b_init(&sig, prn));

    const int code_sp = (int)(fs * E1B_E1_CODE_PERIOD);
    Complex_f_t *win = (Complex_f_t *)malloc((size_t)2 * code_sp * sizeof(Complex_f_t));
    TEST_ASSERT_NOT_NULL(win);

    E1B_Channel_t ch;
    TEST_ASSERT_EQUAL_INT(0, e1b_channel_init(&ch, prn, fs, fi, false, false, 0));
    e1b_channel_admit_acquisition(&ch);

    double lock_ts = 0.0, kh_ts = 0.0, inject_ts = 0.0;
    double base_off = 0.0, final_off = 0.0;
    double pre_max = 0.0, post_max = 0.0;
    int injected = 0, tracking_at_end = 0;
    const long max_periods = (long)(10.0 / E1B_E1_CODE_PERIOD);

    for (long k = 1; k < max_periods; k++) {
        const double ts = (double)k * E1B_E1_CODE_PERIOD;

        /* Inject the step once the KH loops have settled (0.4 s). */
        if (!injected && kh_ts > 0.0 && ts >= kh_ts + 0.4) {
            base_off = ch.trk.code_off_sec;
            code_off_chips += delta_chips;
            inject_ts = ts;
            injected = 1;
        }

        /* Synthesize the 2-period correlation window on the fly so the
         * code-phase step lands mid-stream. */
        for (int j = 0; j < 2 * code_sp; j++) {
            const long n = (k - 1) * code_sp + j;
            const double t = (double)n / fs;
            double chip = E1B_E1_SUBCHIP_RATE * (1.0 + doppler / E1B_L1_HZ) * t
                        + code_off_chips;
            long idx = ((long)floor(chip)) % E1B_E1_CODE_LEN;
            if (idx < 0) idx += E1B_E1_CODE_LEN;
            const double c = sig.code[idx];
            const double ph = 2.0 * M_PI * (fi + doppler) * t;
            win[j] = e1b_cf((float)(amp * c * cos(ph) + noise_sigma * gauss()),
                            (float)(amp * c * sin(ph) + noise_sigma * gauss()));
        }

        e1b_channel_process(&ch, win, ts);

        if (e1b_channel_is_tracking(&ch)) {
            if (lock_ts == 0.0) lock_ts = ts;
            /* Switch to KH after the DEFAULT loops have settled. */
            if (kh_ts == 0.0 && ts >= lock_ts + 0.4) {
                ch.trk.loop_filter = E1B_LOOP_FILTER_KH;
                kh_ts = ts;
            }
            const double h = fabs(ch.trk.err_code_prev_kh);
            if (!injected) {
                if (kh_ts > 0.0 && h > pre_max) pre_max = h;
            } else {
                if (h > post_max) post_max = h;
                final_off = ch.trk.code_off_sec;
                tracking_at_end = 1;
            }
        } else {
            tracking_at_end = 0;
        }

        if (injected && ts >= inject_ts + 2.0) break;
    }

    printf("kh_dll: lock=%.2fs kh=%.2fs inject=%.2fs pre_max=%.3e post_max=%.3e "
           "d_off=%.3e (step=%.3e)\n",
           lock_ts, kh_ts, inject_ts, pre_max, post_max,
           final_off - base_off, delta_sec);

    TEST_ASSERT_TRUE(lock_ts > 0.0 && lock_ts < 4.0);
    TEST_ASSERT_TRUE(injected);
    TEST_ASSERT_TRUE(tracking_at_end);
    /* Step-driven history must dominate the noise-floor jitter. The BOC(1,1)
     * dot-product discriminator at 0.2 sub-chip offset gives disc ~ 1.3,
     * i.e. err_code ~ 3e-7 s. */
    TEST_ASSERT_TRUE(post_max > 1e-8);
    TEST_ASSERT_TRUE(post_max > 5.0 * pre_max);
    /* Alignment invariant: code_off_sec*(code_len/code_sec) + code_off_chips
     * == 0 (mod code_len) => a +delta_chips signal step must DECREASE
     * code_off_sec by delta_sec as the loop converges. The KH loop's first
     * update applies the full derivative kick (~sqrt(2)*wn*err*t_u), then
     * converges along its slow mode; after 2 s only partial convergence is
     * expected, but the kick alone must be clearly visible. */
    const double d_off = final_off - base_off;
    TEST_ASSERT_TRUE(d_off < -0.02 * delta_sec);
    TEST_ASSERT_TRUE(d_off > -1.6 * delta_sec);

    e1b_channel_free(&ch);
    free(win);
}

void test_fade_tap_holds_power_boc_and_cboc(void)
{
    const double mean = 1.0;
    /* Prompt null from a sampled BOC(1,1) grid crossing; E or L still strong. */
    TEST_ASSERT_TRUE(e1b_tracking_fade_tap_holds_power(false, 0.01, 0.5, 0.02, mean));
    TEST_ASSERT_TRUE(e1b_tracking_fade_tap_holds_power(false, 0.01, 0.02, 0.5, mean));
    /* All taps low is still a real fade. */
    TEST_ASSERT_FALSE(e1b_tracking_fade_tap_holds_power(false, 0.01, 0.02, 0.03, mean));
    /* CBOC keeps prompt-only fade semantics (existing threshold). */
    TEST_ASSERT_FALSE(e1b_tracking_fade_tap_holds_power(true, 0.01, 0.5, 0.5, mean));
    TEST_ASSERT_TRUE(e1b_tracking_fade_tap_holds_power(true, 0.5, 0.01, 0.01, mean));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_kh_dll_filter_formula_and_history);
    RUN_TEST(test_kh_dll_step_response);
    RUN_TEST(test_kh_dll_history_reset_on_init);
    RUN_TEST(test_kh_dll_receiver_step);
    RUN_TEST(test_fade_tap_holds_power_boc_and_cboc);
    return UNITY_END();
}