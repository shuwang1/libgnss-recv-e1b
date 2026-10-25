/*
 * test_half_rate_guard — verify the tracking loop's half-rate monitor fires
 * on a real one-step (125 Hz) false lock and restores the true doppler,
 * instead of only proving (as synthtest does) that it stays silent on
 * healthy locks.
 *
 * Method: synth the same deterministic E1-B PRN12 signal as synthtest, let
 * the channel lock cleanly, then one step BEFORE the monitor's decision
 * point (baseline + HALF_RATE_WINDOW ~ 11.0 s) inject +125 Hz into
 * trk.doppler_hz. If the monitor works, the very next processed periods read
 * doppler back at truth; without the monitor the FLL removes that error at
 * ~1.5 Hz per 4 ms period, so sampling doppler shortly after the decision
 * window discriminates guard-vs-loops. A guard that never fires (the
 * float-code_sec +75 Hz bias shipped once and inverted this whole test)
 * fails immediately; one that fires on the healthy control run breaks
 * synthtest's zero-overshoot final instead.
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "channel.h"
#include "signal.h"
#include "constants.h"

static uint64_t rng = 0x9e3779b97f4a7c15ULL;
static double urand(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (double)(rng >> 11) / (double)(1ULL << 53);
}
static double gauss(void)
{
    double u1 = urand(), u2 = urand();
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

int main(void)
{
    const double fs = 4.092e6, fi = 0.0;
    const int prn = 12;
    const double doppler = 1234.5;
    const double code_off_chips = 0.37 * E1B_E1_CODE_LEN;
    const double duration = 16.0;
    const double amp = 1.0;
    const double noise_sigma = 0.35;
    const double step_hz = 1.0 / (2.0 * E1B_E1_CODE_PERIOD); /* 125 Hz */

    /* the monitor evaluates at baseline(elapsed>T_FPULLIN+4) + 6 s; the
     * injection must land before that, after the loops are settled */
    const double inject_ts = 10.95;
    /* sample the guard's verdict inside the first 100 ms of the decision
     * window: far too fast for the FLL alone to move a 125 Hz error */
    const double verdict_ts = 11.10;

    e1b_signal_e1b_t sig;
    if (e1b_signal_e1b_init(&sig, prn) != 0) { printf("signal init FAIL\n"); return 1; }

    int code_sp = (int)(fs * E1B_E1_CODE_PERIOD);
    long total_periods = (long)(duration / E1B_E1_CODE_PERIOD);
    long total = total_periods * code_sp;
    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total * sizeof(Complex_f_t));
    if (!buf) { printf("alloc FAIL\n"); return 1; }

    const double fc = E1B_L1_HZ;
    const double subchip_rate = E1B_E1_SUBCHIP_RATE * (1.0 + doppler / fc);
    for (long n = 0; n < total; n++) {
        double t = (double)n / fs;
        double chip = subchip_rate * t + code_off_chips;
        long idx = ((long)floor(chip)) % E1B_E1_CODE_LEN;
        if (idx < 0) idx += E1B_E1_CODE_LEN;
        double c = sig.code[idx];
        double ph = 2.0 * M_PI * (fi + doppler) * t;
        buf[n] = e1b_cf((float)(amp * c * cos(ph) + noise_sigma * gauss()),
                        (float)(amp * c * sin(ph) + noise_sigma * gauss()));
    }

    E1B_Channel_t ch;
    if (e1b_channel_init(&ch, prn, fs, fi, false, true, 0) != 0) { printf("chan init FAIL\n"); return 1; }
    e1b_channel_admit_acquisition(&ch);

    double lock_ts = 0.0, final_dopp = 0.0, verdict_dopp = -1.0;
    long track_periods = 0;
    int injected = 0;
    for (long k = 1; k < total_periods; k++) {
        const Complex_f_t *window = buf + (k - 1) * code_sp;
        double ts = (double)k * E1B_E1_CODE_PERIOD;
        if (!injected && ts >= inject_ts && e1b_channel_is_tracking(&ch)) {
            ch.trk.doppler_hz += step_hz;   /* force one-step false lock */
            injected = 1;
        }
        e1b_channel_process(&ch, window, ts);
        if (e1b_channel_is_tracking(&ch)) {
            if (lock_ts == 0.0) lock_ts = ts;
            track_periods++;
            final_dopp = ch.trk.doppler_hz;
            if (injected && verdict_dopp < 0.0 && ts >= verdict_ts)
                verdict_dopp = ch.trk.doppler_hz;
        }
        if (e1b_channel_wants_acq(&ch)) e1b_channel_admit_acquisition(&ch);
    }

    printf("\n== half-rate guard: PRN%d dopp=%.1f Hz, forced +%.0f Hz at ts=%.2f ==\n",
           prn, doppler, step_hz, inject_ts);
    printf("  lock_ts=%.2f s  tracked=%.2f s  dopp@%.2fs=%.1f Hz  final=%.1f (err %.1f)\n",
           lock_ts, track_periods * E1B_E1_CODE_PERIOD, verdict_ts,
           verdict_dopp, final_dopp, final_dopp - doppler);

    int ok = 1;
    if (!injected) { printf("  FAIL: never tracked at injection point\n"); ok = 0; }
    if (verdict_dopp < 0.0 || fabs(verdict_dopp - doppler) > 10.0) {
        printf("  FAIL: guard did not restore doppler within the decision window"
               " (verdict %.1f vs truth %.1f)\n", verdict_dopp, doppler); ok = 0;
    }
    if (fabs(final_dopp - doppler) > 10.0) { printf("  FAIL: drift after correction\n"); ok = 0; }
    if (track_periods * E1B_E1_CODE_PERIOD < duration * 0.5) { printf("  FAIL: lost track\n"); ok = 0; }
    printf("== %s ==\n", ok ? "PASS" : "FAIL");

    e1b_channel_free(&ch);
    free(buf);
    return ok ? 0 : 1;
}
