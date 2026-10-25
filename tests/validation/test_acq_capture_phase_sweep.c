/*
 * test_acq_capture_phase_sweep — acquisition must find a satellite at every
 * code phase, measured on a capture produced by the generator itself.
 *
 * Why this exists next to test_acq_code_phase_sweep: that one synthesises with
 * a single gen_e1b_synth call, and this one measures a capture the generator
 * itself produced -- per 0.1 s block, with its gain, composite and AGC -- which
 * is the path the original field observation came from.  They AGREE: a blind
 * band of roughly 2900-3400 samples (18-21% of the code period) sitting across
 * the period boundary, reproduced at 4.092 MHz by both routes.  An earlier
 * reading of the capture data suggested the two disagreed; that was my own
 * arithmetic, which treated a band wrapping the period end as a narrow one
 * after 500 samples.
 *
 * The assertion is "every shift acquires", which makes no claim about where the
 * band is, so it cannot bake in the phase-sign confusion that has already cost
 * this investigation several wrong turns. When the defect is fixed every shift
 * passes; anything else is red.
 *
 * Requires the sibling generator build (same condition as test_gen_recv's
 * registration). If the binary is missing this FAILS loudly rather than
 * skipping -- a test that exits 0 without its input is not a test.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

#include "channel.h"
#include "constants.h"

#ifndef GEN_CLI
#define GEN_CLI ""
#endif
#ifndef GEN_RINEX
#define GEN_RINEX ""
#endif

#define FS          4092000.0
#define DUR_S       20.0
#define WIN_S_DEFAULT 10.0
#define STEP_DEFAULT  500
#define TEST_PRN    3
#ifndef TEST_TMP_CAPTURE
#define TEST_TMP_CAPTURE "/tmp/e1b_acq_phase_capture.bin"
#endif

static int run_shift(const int16_t *iq, long total_samples, int code_sp,
                     long win_periods, int shift)
{
    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total_samples * sizeof *buf);
    Complex_f_t *win = (Complex_f_t *)malloc((size_t)code_sp * 2 * sizeof *win);
    if (!buf || !win) { free(buf); free(win); return -1; }

    /* Convert int16 pairs to complex, then cyclically shift by `shift` samples. */
    for (long i = 0; i < total_samples; i++) {
        long s = i + shift;
        if (s >= total_samples)
            s -= total_samples;
        buf[i] = e1b_cf((float)iq[2 * s], (float)iq[2 * s + 1]);
    }

    E1B_Channel_t ch;
    if (e1b_channel_init(&ch, TEST_PRN, FS, 0.0, false, false, 0) != 0) {
        free(buf); free(win);
        return -1;
    }
    e1b_channel_admit_acquisition(&ch);

    int locked = 0;
    /* Sliding two-period window, matching e1b_receiver_run: the previous code
     * period in the first half, the one just read in the second. */
    Complex_f_t *w = win;
    memcpy(w, buf, (size_t)code_sp * sizeof *w);
    for (long k = 1; k < win_periods; k++) {
        memcpy(w + code_sp, buf + k * code_sp, (size_t)code_sp * sizeof *w);
        e1b_channel_process(&ch, w, (double)k * E1B_E1_CODE_PERIOD);
        /* Roll the current period into the history half for the next call. */
        memcpy(w, w + code_sp, (size_t)code_sp * sizeof *w);
        if (e1b_channel_is_tracking(&ch)) { locked = 1; break; }
        if (e1b_channel_wants_acq(&ch)) e1b_channel_admit_acquisition(&ch);
    }
    e1b_channel_free(&ch);
    free(buf); free(win);
    return locked;
}

int main(int argc, char **argv)
{
    const double win_s = (argc > 1) ? atof(argv[1]) : WIN_S_DEFAULT;
    const int step = (argc > 2) ? atoi(argv[2]) : STEP_DEFAULT;

    if (GEN_CLI[0] == '\0' || GEN_RINEX[0] == '\0') {
        printf("FAIL: generator path not configured at build time\n");
        return 1;
    }

    char cmd[2048];
    snprintf(cmd, sizeof cmd,
             "%s -e %s -o %s -d %.1f -s %d -l 35.6674,139.7917,100.0 "
             "-c 0 --boc11 -m 60 > /dev/null 2>&1",
             GEN_CLI, GEN_RINEX, TEST_TMP_CAPTURE, DUR_S, (int)FS);
    if (system(cmd) != 0) {
        printf("FAIL: could not run the generator:\n  %s\n", cmd);
        printf("Build libgnss-gen-e1b first (this gate measures its output).\n");
        return 1;
    }

    FILE *f = fopen(TEST_TMP_CAPTURE, "rb");
    if (!f) {
        printf("FAIL: generator produced no capture at %s\n", TEST_TMP_CAPTURE);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    long total_samples = bytes / 4;          /* int16 I + int16 Q */
    int16_t *iq = (int16_t *)malloc((size_t)bytes);
    if (!iq || fread(iq, 1, (size_t)bytes, f) != (size_t)bytes) {
        printf("FAIL: could not read the capture\n");
        fclose(f); free(iq);
        return 1;
    }
    fclose(f);
    remove(TEST_TMP_CAPTURE);

    const int code_sp = (int)llround(FS * E1B_E1_CODE_PERIOD);
    const long win_periods = (long)(win_s / E1B_E1_CODE_PERIOD);
    printf("capture phase sweep: %ld samples (%.1f s), period=%d samples, "
           "window=%.1f s, step=%d\n",
           total_samples, DUR_S, code_sp, win_s, step);

    if (total_samples < (long)code_sp * win_periods + code_sp) {
        printf("FAIL: capture shorter than one probe window (%ld samples)\n",
               total_samples);
        free(iq);
        return 1;
    }

    int tried = 0, failed = 0;
    for (int shift = 0; shift < code_sp; shift += step) {
        int ok = run_shift(iq, total_samples, code_sp, win_periods, shift);
        tried++;
        if (ok != 1) {
            failed++;
            printf("  shift %5d samples (%6.2f chips): %s\n", shift,
                   shift / (FS / 1.023e6), ok < 0 ? "ERROR" : "NEVER ACQUIRED");
        }
    }
    free(iq);

    printf("\n%d of %d code phases failed to acquire from a generator capture\n",
           failed, tried);
    if (failed) {
        printf("== FAIL: acquisition is blind to %d of %d phases ==\n", failed, tried);
        return 1;
    }
    printf("== PASS ==\n");
    return 0;
}
