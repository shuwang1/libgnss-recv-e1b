/*
 * synthtest — synthesize a Galileo E1-B signal for one PRN and verify the
 * channel acquires and tracks it (no recording needed). Exercises acquisition
 * (FFT search) and the FLL/PLL/DLL tracking loops end to end.
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "channel.h"
#include "signal.h"
#include "constants.h"

/* deterministic gaussian noise (Box-Muller) */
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
    const double doppler = 1234.5;    /* Hz  */
    const double code_off_chips = 0.37 * E1B_E1_CODE_LEN;
    const double duration = 16.0;     /* s (>11 s so the half-rate monitor engages) */
    const double amp = 1.0;
    const double noise_sigma = 0.35;

    e1b_signal_e1b_t sig;
    if (e1b_signal_e1b_init(&sig, prn) != 0) { printf("signal init FAIL\n"); return 1; }

    int code_sp = (int)(fs * E1B_E1_CODE_PERIOD);
    long total_periods = (long)(duration / E1B_E1_CODE_PERIOD);
    long total = total_periods * code_sp;
    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total * sizeof(Complex_f_t));
    if (!buf) { printf("alloc FAIL\n"); return 1; }

    /* Faithful model: code advances at (1 + dopp/fc) x nominal; carrier at
     * fi + dopp. Sub-chip rate = 2 * 1.023 MHz. */
    const double fc = E1B_L1_HZ;
    const double subchip_rate = E1B_E1_SUBCHIP_RATE * (1.0 + doppler / fc);
    for (long n = 0; n < total; n++) {
        double t = (double)n / fs;
        double chip = subchip_rate * t + code_off_chips;
        long idx = ((long)floor(chip)) % E1B_E1_CODE_LEN;
        if (idx < 0) idx += E1B_E1_CODE_LEN;
        double c = sig.code[idx];
        double ph = 2.0 * M_PI * (fi + doppler) * t;
        double re = amp * c * cos(ph) + noise_sigma * gauss();
        double im = amp * c * sin(ph) + noise_sigma * gauss();
        buf[n] = e1b_cf((float)re, (float)im);
    }

    E1B_Channel_t ch;
    if (e1b_channel_init(&ch, prn, fs, fi, false, true, 0) != 0) { printf("chan init FAIL\n"); return 1; }
    /* born idle wanting to search — admit it immediately */
    e1b_channel_admit_acquisition(&ch);

    double lock_ts = 0.0, final_dopp = 0.0;
    long track_periods = 0;
    for (long k = 1; k < total_periods; k++) {
        const Complex_f_t *window = buf + (k - 1) * code_sp;
        double ts = (double)k * E1B_E1_CODE_PERIOD;
        e1b_channel_process(&ch, window, ts);
        if (e1b_channel_is_tracking(&ch)) {
            if (lock_ts == 0.0) lock_ts = ts;
            track_periods++;
            final_dopp = ch.trk.doppler_hz;
        }
        /* re-admit if it dropped back to idle-wanting */
        if (e1b_channel_wants_acq(&ch)) e1b_channel_admit_acquisition(&ch);
    }

    printf("\n== synth E1-B PRN%d: dopp=%.1f Hz, code_off=%.3f chips ==\n",
           prn, doppler, code_off_chips);
    printf("  lock_ts=%.2f s  tracked=%.2f s  final cn0=%.1f  final dopp=%.1f Hz (err %.1f)\n",
           lock_ts, track_periods * E1B_E1_CODE_PERIOD, ch.trk.cn0, final_dopp,
           final_dopp - doppler);

    int ok = 1;
    if (lock_ts == 0.0 || lock_ts > 2.0) { printf("  FAIL: did not lock within 2 s\n"); ok = 0; }
    if (fabs(final_dopp - doppler) > 50.0) { printf("  FAIL: doppler not converged\n"); ok = 0; }
    if (track_periods * E1B_E1_CODE_PERIOD < duration * 0.5) { printf("  FAIL: lost track\n"); ok = 0; }
    printf("== %s ==\n", ok ? "PASS" : "FAIL");

    e1b_channel_free(&ch);
    free(buf);
    return ok ? 0 : 1;
}
