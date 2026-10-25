/*
 * test_acq_code_phase_sweep — acquisition must find a satellite at ANY code
 * phase within the code period.
 *
 * RED BY DESIGN until the blind zone is fixed. It pins a measured defect: a
 * single-carrier PRN 3 capture from libgnss-gen-e1b at the Tokyo site was never
 * acquired, while the byte-identical capture cyclically shifted by 500..12288
 * samples acquired at 60.8 dB-Hz and decoded 3 I/NAV words -- and shifting by a
 * whole code period (16368 samples at 4.092 MHz) failed again. So the blind
 * region is fixed in the phase space and recurs once per period.
 *
 * Width, and a correction. Measured on a generator capture (see
 * test_acq_capture_phase_sweep) the band is roughly 2900-3400 samples, and this
 * synthesised sweep puts it near 3000 -- the two routes agree. An intermediate
 * reading of mine claimed they disagreed by an order of magnitude; that was my
 * own arithmetic, which treated a band wrapping the period end as a narrow one
 * lying beyond 500 samples. Three candidate explanations were tested with the
 * optional arguments below and all three are dead:
 *   - sub-sample grid alignment: an integer initial phase (203.0 chips) and
 *     Tokyo's exact fractional seed (203.1827 chips) both fail 14 of 66; the
 *     zone only changes position, never size;
 *   - dwell opportunity: identical sets at 0.6 s, 2.0 s and, on the capture
 *     route, 4.0 s and 10.0 s per phase -- so this is a blind band, not slow
 *     acquisition;
 *   - signal level: gain 1.0 and gain 3000 give the identical set.
 *
 * What both measurements agree on is the shape that matters for this gate: some
 * phases within the period never acquire at all, so the assertion below is
 * "every phase acquires", independent of any width figure.
 *
 * Why the test synthesises rather than reading a capture: the generator binary
 * is a cross-repo dependency and the phenomenon does not need it. One render,
 * then cyclic shifts of it, reproduce the measurement exactly and keep the
 * signal itself constant -- only the phase the receiver sees changes.
 *
 * The sweep asserts on acquisition (does the channel reach tracking at all),
 * not on navigation decoding, because that is where the defect lives; a phase
 * that never acquires can never decode, so the weaker claim is the one that
 * localises the bug.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "channel.h"
#include "signal.h"
#include "constants.h"
#include "phy.h"

#define TEST_PRN       3
#define TEST_FS        4092000.0
#define TEST_DOPPLER   (-338.2)      /* the Tokyo geometry that failed */
#define TEST_DUR_S     0.6           /* 150 code periods: ample for a dwell */
#define STEP_SAMPLES   250           /* finer than the measured 250-500 width */

static uint32_t rng_s;
static double urand(void)
{
    rng_s = rng_s * 1103515245u + 12345u;
    return (double)((rng_s >> 8) & 0xffffff) / (double)0x1000000;
}

/* Render one continuous stretch of PRN 3 BOC(1,1) and return it as complex
 * float, plus the symbol stream that modulates it. */
static Complex_f_t *render(long total_samples, long periods, double init_chips,
                           double dur_s, double gain)
{
    e1b_signal_e1b_t sig;
    if (e1b_signal_e1b_init(&sig, TEST_PRN) != 0) {
        printf("  FAIL: signal init\n");
        return NULL;
    }
    static uint32_t code_words[(E1B_E1_PRIMARY_LEN + 31) / 32];
    {
        short chips[E1B_E1_PRIMARY_LEN];
        for (int i = 0; i < E1B_E1_PRIMARY_LEN; i++)
            chips[i] = sig.code[2 * i];
        e1b_pack_code_chips(code_words, chips, E1B_E1_PRIMARY_LEN);
    }

    int stream_len = periods + 2;
    uint8_t *stream = (uint8_t *)malloc((size_t)stream_len);
    rng_s = 20260919u;                       /* deterministic data pattern */
    for (int i = 0; i < stream_len; i++)
        stream[i] = (uint8_t)(urand() < 0.5 ? 0 : 1);

    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total_samples * sizeof *buf);
    if (!stream || !buf) { free(stream); free(buf); return NULL; }

    gen_e1b_synth_cfg_t cfg = {
        .prn        = TEST_PRN,
        .fs         = TEST_FS,
        .fi         = 0.0,
        .doppler_hz = TEST_DOPPLER,
        .cn0_dbhz   = 0.0,          /* noise-free: the defect is not SNR-driven */
        .gain       = gain,
        .code       = code_words,
        /* 32.32 fixed chips in [0, CA_SEQ_LEN_E1) -- phy.h:74.  A fractional
         * value is what makes the sub-sample alignment experiment possible:
         * 0 puts every code edge exactly on a sample boundary. */
        .code_phase = (uint64_t)(init_chips * 4294967296.0),
    };
    long got = gen_e1b_synth(&cfg, stream, stream_len, dur_s,
                             (float *)buf, total_samples);
    free(stream);
    if (got < 0) {
        printf("  FAIL: synth returned %ld\n", got);
        free(buf);
        return NULL;
    }
    return buf;
}

/* Feed a cyclically shifted copy of the render to one channel and report
 * whether acquisition ever admitted it to tracking. */
static int acquires_at(const Complex_f_t *base, long total_samples, int code_sp,
                       long periods, int shift)
{
    /* Cyclic shift by `shift` COMPLEX samples.  The byte arithmetic is the
     * whole point of this line: a sample is sizeof(Complex_f_t), and shifting
     * by anything that is not a multiple of it swaps I and Q, which fails
     * acquisition for reasons that have nothing to do with code phase. */
    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total_samples * sizeof *buf);
    if (!buf)
        return -1;
    long tail = total_samples - shift;
    memcpy(buf, base + shift, (size_t)tail * sizeof *buf);
    memcpy(buf + tail, base, (size_t)shift * sizeof *buf);

    E1B_Channel_t ch;
    if (e1b_channel_init(&ch, TEST_PRN, TEST_FS, 0.0, false, false, 0) != 0) {
        free(buf);
        return -1;
    }
    e1b_channel_admit_acquisition(&ch);

    int locked = 0;
    for (long k = 1; k < periods && !locked; k++) {
        e1b_channel_process(&ch, buf + (k - 1) * code_sp,
                            (double)k * E1B_E1_CODE_PERIOD);
        if (e1b_channel_is_tracking(&ch))
            locked = 1;
        if (e1b_channel_wants_acq(&ch))
            e1b_channel_admit_acquisition(&ch);
    }
    e1b_channel_free(&ch);
    free(buf);
    return locked;
}

int main(int argc, char **argv)
{
    /* Optional initial code phase, in chips.  203.1827 reproduces the Tokyo
     * seed exactly (812.73 samples at 4.092 MHz); 203.0 is the same integer
     * position with no sub-sample offset, which separates "where in the period"
     * from "aligned to the sample grid".  Default 0 keeps the committed gate.
     *
     * Optional second argument: seconds of signal per phase.  This matters
     * because a phase that is merely slow to acquire is a different defect from
     * one that is blind -- the int16 capture this was modelled on carried 10 s,
     * while the default here is 0.6 s. */
    const double init_chips = (argc > 1) ? atof(argv[1]) : 0.0;
    const double dur_s = (argc > 2) ? atof(argv[2]) : TEST_DUR_S;
    /* Third knob: signal amplitude.  The generator renders on a x100 scale and
     * the AGC drives the file to ~7500 RMS, so a bare render at gain 1.0 is
     * thousands of times quieter than the capture this was modelled on.  If the
     * blind zone's width depends on this, the default gate is measuring a
     * different regime from the one the field defect lives in. */
    const double gain = (argc > 3) ? atof(argv[3]) : 1.0;
    /* Fourth knob: stop after N phases.  The phase ladder only ever needs the
     * first one, since the profiled dwell belongs to shift 0. */
    const int max_phases = (argc > 4) ? atoi(argv[4]) : 0;
    const long periods = (long)(dur_s / E1B_E1_CODE_PERIOD);
    const int code_sp = (int)llround(TEST_FS * E1B_E1_CODE_PERIOD);
    const long total_samples = periods * code_sp;

    printf("acq code-phase sweep: PRN %d, %.1f Hz Doppler, fs=%.3f MHz, "
           "period=%d samples, %ld periods (%.1f s), initial phase %.4f chips, "
           "gain %.1f\n",
           TEST_PRN, TEST_DOPPLER, TEST_FS / 1e6, code_sp, periods, dur_s,
           init_chips, gain);

    Complex_f_t *base = render(total_samples, periods, init_chips, dur_s, gain);
    if (!base)
        return 1;

    int tried = 0, failed = 0;
    int first_fail = -1, last_fail = -1;
    for (int shift = 0; shift < code_sp; shift += STEP_SAMPLES) {
        int ok = acquires_at(base, total_samples, code_sp, periods, shift);
        tried++;
        if (ok == 1)
            printf("  phase %5d samples (%6.2f chips): acquired\n", shift,
                   shift / (TEST_FS / 1.023e6));
        else {
            if (first_fail < 0)
                first_fail = shift;
            last_fail = shift;
            failed++;
            printf("  phase %5d samples (%6.2f chips): %s\n", shift,
                   shift / (TEST_FS / 1.023e6), ok < 0 ? "ERROR" : "NEVER ACQUIRED");
        }
        if (max_phases > 0 && tried >= max_phases)
            break;
    }

    printf("\n%d of %d phases failed to acquire", failed, tried);
    if (failed)
        printf(" (blind from %d to %d samples, step %d)", first_fail, last_fail,
               STEP_SAMPLES);
    printf("\n");
    free(base);

    if (failed > 0) {
        printf("== FAIL: acquisition is blind to %d of %d code phases ==\n",
               failed, tried);
        return 1;
    }
    printf("== PASS ==\n");
    return 0;
}
