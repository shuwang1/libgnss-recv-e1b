/*
 * test_gen_recv — integration test: Galileo E1-B generator PHY → receiver.
 *
 * Uses the receiver's I/NAV encoder to produce navigation symbols, then
 * the generator's gen_e1b_synth() (BOC(1,1) modulator with Doppler and
 * AWGN) to produce IQ samples. The receiver's full acquisition → tracking
 * → I/NAV decode chain runs on the synthesized signal, and the recovered
 * ephemeris is verified against the injected orbit/clock.
 *
 * Generator: libgnss-gen-e1b  (PHY: e1b_synth.c)
 * Receiver:  libgnss-recv-e1b (acquisition, tracking, I/NAV decoder)
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

/* receiver headers */
#include "channel.h"
#include "signal.h"
#include "constants.h"
#include "inav.h"
#include "ephemeris.h"

/* generator PHY (no type conflicts — phy.h has no ephem_t) */
#include "phy.h"

/* ------------------------------------------------------------------ */
static void fill_eph(ephem_t *e)
{
    e1b_ephemeris_init(e, 12);
    e->iode = 42;
    e->toe.sec = 36000;
    e->toc.sec = 36000;
    e->toe.week = 1234;
    e->tow = 36030;
    e->sqrtA = sqrt(29600000.0);
    e->A = 29600000.0;
    e->ecc = 1.5e-4;
    e->inc0 = 0.96;
    e->M0 = 0.5;
    e->OMG0 = 0.3;
    e->aop = -1.0;
    e->OMGd = -5.0e-9;
    e->deltan = 2.6e-9;
    e->cuc = 1.0e-6;
    e->cus = 2.0e-6;
    e->crc = 110.0;
    e->crs = 50.0;
    e->cic = 1.0e-7;
    e->cis = -1.0e-7;
    e->idot = 1.0e-10;
    e->af[0] = 1.0e-4;
    e->af[1] = 1.0e-12;
    e->af[2] = 0.0;
    e->tgd[0] = 5.0e-9;
    e->ai0 = 80.25;
    e->ai1 = -0.34;
    e->ai2 = 0.005;
    e->iono_storm = 0x05;
}

/* ------------------------------------------------------------------ */
int main(void)
{
    const int    prn      = 12;
    const double fs       = 4.092e6;
    const double doppler  = -800.0;
    const double duration = 38.0;
    const double cn0      = 45.0;

    /* 1. set up ephemeris (receiver format) */
    ephem_t src;
    fill_eph(&src);

    /* 2. generate I/NAV symbol stream via receiver's encoder */
    const int reps = 4;
    const int nwords = 5;
    const int pages = reps * nwords;
    const int stream_len = pages * 500;
    uint8_t *stream = (uint8_t *)malloc((size_t)stream_len);
    if (!stream) { printf("alloc FAIL (stream)\n"); return 1; }

    int si = 0;
    for (int rep = 0; rep < reps; rep++) {
        for (uint8_t wt = 1; wt <= nwords; wt++) {
            e1b_inav_word_t w;
            e1b_inav_encode_word(&src, wt, &w);
            e1b_inav_encode_page(&w, stream + si);
            si += 500;
        }
    }

    /* 3. synthesize IQ via the generator's PHY */
    int  code_sp       = (int)(fs * E1B_E1_CODE_PERIOD);
    long total_periods = (long)(duration / E1B_E1_CODE_PERIOD);
    long total_samples = total_periods * code_sp;

    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total_samples * sizeof(Complex_f_t));
    if (!buf) { printf("alloc FAIL (%ld samples)\n", total_samples); return 1; }

    /* The synthesizer takes a caller-supplied E1-B BOC(1,1) replica; use the
     * receiver's own (same gencode_E1B + BOC(1,1) lineage). */
    e1b_signal_e1b_t sig;
    if (e1b_signal_e1b_init(&sig, prn) != 0) { printf("signal init FAIL\n"); return 1; }

    /* The generator PHY wants the primary code bit-packed MSB-first, one bit per
     * chip (phy.h:51, e1b_pack_code_chips), not the receiver's 8184-entry
     * sub-chip replica.  Thin the sub-chips back to 4092 chips -- BOC(1,1) makes
     * code[2i] == -code[2i+1] -- then pack.  Passing the unpacked array
     * compiles with only a warning and synthesises a garbage PRN, which the
     * receiver can never acquire. */
    static uint32_t code_words[(E1B_E1_PRIMARY_LEN + 31) / 32];
    {
        short chips[E1B_E1_PRIMARY_LEN];
        for (int i = 0; i < E1B_E1_PRIMARY_LEN; i++)
            chips[i] = sig.code[2 * i];
        e1b_pack_code_chips(code_words, chips, E1B_E1_PRIMARY_LEN);
    }

    gen_e1b_synth_cfg_t cfg = {
        .prn        = prn,
        .fs         = fs,
        .fi         = 0.0,
        .doppler_hz = doppler,
        .cn0_dbhz   = cn0,
        .gain       = 1.0,
        .code       = code_words,
    };

    long nsamp = gen_e1b_synth(&cfg, stream, stream_len, duration,
                               (float *)buf, total_samples);
    if (nsamp < 0) { printf("PHY synth FAIL\n"); return 1; }
    printf("Synthesized %ld IQ samples (%.1f s) via gen_e1b_synth()\n",
           nsamp, duration);

    /* 4. run the receiver channel */
    E1B_Channel_t ch;
    e1b_channel_init(&ch, prn, fs, 0.0, false, true, 0);
    e1b_channel_admit_acquisition(&ch);

    for (long k = 1; k < total_periods; k++) {
        e1b_channel_process(&ch, buf + (k - 1) * code_sp,
                           (double)k * E1B_E1_CODE_PERIOD);
        if (e1b_channel_wants_acq(&ch))
            e1b_channel_admit_acquisition(&ch);
    }

    /* 5. verify decoded ephemeris */
    const ephem_t *e = &ch.nav.eph;

    printf("\n== gen→recv E1-B PRN%d  dopp=%.0f Hz  %.0fs  CN0=%.0f ==\n",
           prn, doppler, duration, cn0);
    printf("  cn0=%.1f  words_ok=%lu  eph_pages=%d/5  valid=%d  anchored=%d\n",
           ch.trk.cn0, ch.nav.words_ok, e1b_ephemeris_pages(e),
           e1b_ephemeris_is_valid(e), ch.nav.has_anchor);

    int ok = 1;
    if (!e1b_ephemeris_is_valid(e)) {
        printf("  FAIL: no valid ephemeris\n"); ok = 0;
    } else {
        if (e->toe.week != src.toe.week)
            { printf("  FAIL: week %d != %d\n", e->toe.week, src.toe.week); ok = 0; }
        if (e->toe.sec != src.toe.sec)
            { printf("  FAIL: toe %.0f != %.0f\n", e->toe.sec, src.toe.sec); ok = 0; }
        if (fabs(e->A - src.A) > 1.0)
            { printf("  FAIL: A %.1f != %.1f\n", e->A, src.A); ok = 0; }
        if (fabs(e->ecc - src.ecc) > 1e-9)
            { printf("  FAIL: ecc %.3e\n", e->ecc); ok = 0; }
        if (fabs(e->inc0 - src.inc0) > 1e-9)
            { printf("  FAIL: i0 %.6f\n", e->inc0); ok = 0; }
        if (e->OMGd >= 0.0)
            { printf("  FAIL: omg_dot sign\n"); ok = 0; }
        if (!ch.nav.has_anchor)
            { printf("  FAIL: no tx-time anchor\n"); ok = 0; }
    }
    printf("== %s ==\n\n", ok ? "PASS" : "FAIL");

    e1b_channel_free(&ch);
    free(buf);
    free(stream);
    return ok ? 0 : 1;
}
