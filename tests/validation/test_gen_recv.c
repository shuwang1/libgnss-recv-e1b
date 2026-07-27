/*
 * test_gen_recv — integration test: Galileo E1-B generator → receiver.
 *
 * Uses the generator's I/NAV message encoder (inav-msg.c) and PHY synthesizer
 * (e1b_synth.c) to produce a BOC(1,1) E1-B baseband signal carrying real
 * ephemeris pages, then runs the receiver's full acquisition → tracking →
 * I/NAV decode chain and verifies the recovered ephemeris matches the
 * injected orbit/clock.
 *
 * Generator: libgnss-gen-e1b  (MAC + PHY)
 * Receiver:  libgnss-recv-e1b (acquisition, tracking, I/NAV decoder)
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

/* ---- receiver headers ---- */
#include "channel.h"
#include "signal.h"
#include "inav.h"
#include "ephemeris.h"
#include "dsp.h"

/* ---- generator headers ---- */
#include "structures.h"   /* ephem_t, ionoutc_t, galtime_t … */
#include "phy.h"          /* gen_e1b_synth …                 */

/* generator functions defined in inav-msg.c (no header) */
extern void generate_page(galtime_t g, ephem_t *eph, ionoutc_t *ionoutc,
                          int *even_page, int *odd_page, int word_type);
extern void generateFrame(int *half_page, int *frame);

/* ------------------------------------------------------------------ */
static void fill_eph(ephem_t *eph, ionoutc_t *iono)
{
    memset(eph,  0, sizeof(*eph));
    memset(iono, 0, sizeof(*iono));

    eph->svid    = 12;
    eph->iode    = 42;
    eph->toe.sec.sec = 36000;          /* s of week */
    eph->toc.sec.sec = 36000;
    eph->sqrta   = sqrt(29600000.0);
    eph->ecc     = 1.5e-4;
    eph->inc0    = 0.96;
    eph->M0      = 0.5;
    eph->OMG0    = 0.3;
    eph->aop     = -1.0;           /* argument of perigee */
    eph->omgdot  = -5.0e-9;
    eph->deltan  = 2.6e-9;
    eph->cuc     = 1.0e-6;
    eph->cus     = 2.0e-6;
    eph->crc     = 110.0;
    eph->crs     = 50.0;
    eph->cic     = 1.0e-7;
    eph->cis     = -1.0e-7;
    eph->idot    = 1.0e-10;
    eph->af0     = 1.0e-4;
    eph->af1     = 1.0e-12;
    eph->af2     = 0.0;
    eph->bgde5a  = 5.0e-9;
    eph->bgde5b  = 0.0;
    eph->svhlth  = 0;

    iono->ai0 = 80.25;
    iono->ai1 = -0.34;
    iono->ai2 = 0.005;
}

/* ------------------------------------------------------------------ */
int main(void)
{
    const int    prn      = 12;
    const double fs       = 4.092e6;
    const double doppler  = -800.0;
    const double duration = 16.0;   /* seconds of IQ */
    const double cn0      = 45.0;   /* dB-Hz */

    /* ---- 1. set up ephemeris (generator format) ---- */
    ephem_t   eph;
    ionoutc_t iono;
    fill_eph(&eph, &iono);

    /* ---- 2. generate I/NAV symbol stream via the generator ---- */
    const int reps   = 4;
    const int nwords = 6;           /* words 0-5 */
    const int pages  = reps * nwords;
    const int stream_len = pages * PAGE_SIZE;   /* PAGE_SIZE = 500 */
    uint8_t *stream = (uint8_t *)malloc((size_t)stream_len);
    if (!stream) { printf("alloc FAIL (stream)\n"); return 1; }

    /* GPS week = Galileo week + 1024; generator encodes (week - 1024) */
    galtime_t g = { .week = 1234 + 1024, .sec = 36000.0 };

    int si = 0;
    for (int rep = 0; rep < reps; rep++) {
        for (int wt = 0; wt < nwords; wt++) {
            int even_page[120], odd_page[120], page[PAGE_SIZE];
            memset(even_page, 0, sizeof(even_page));
            memset(odd_page,  0, sizeof(odd_page));

            generate_page(g, &eph, &iono, even_page, odd_page, wt);
            generateFrame(even_page, &page[0]);
            generateFrame(odd_page,  &page[250]);

            for (int i = 0; i < PAGE_SIZE; i++)
                stream[si++] = (uint8_t)page[i];

            g.sec += 2.0;          /* next page 2 s later */
        }
    }

    /* ---- 3. synthesize IQ via the generator's PHY ---- */
    int  code_sp       = (int)(fs * E1B_E1_CODE_PERIOD);
    long total_periods = (long)(duration / E1B_E1_CODE_PERIOD);
    long total_samples = total_periods * code_sp;

    e1b_cf_t *buf = (e1b_cf_t *)malloc((size_t)total_samples * sizeof(e1b_cf_t));
    if (!buf) { printf("alloc FAIL (%ld samples)\n", total_samples); return 1; }

    gen_e1b_synth_cfg_t cfg = {
        .prn        = prn,
        .fs         = fs,
        .fi         = 0.0,
        .doppler_hz = doppler,
        .cn0_dbhz   = cn0,
    };

    long nsamp = gen_e1b_synth(&cfg, stream, stream_len, duration,
                               (float *)buf, total_samples);
    if (nsamp < 0) { printf("PHY synth FAIL\n"); return 1; }

    /* ---- 4. run the receiver channel ---- */
    e1b_channel_t ch;
    e1b_channel_init(&ch, prn, fs, 0.0, false, true);
    e1b_channel_admit_acquisition(&ch);

    for (long k = 1; k < total_periods; k++) {
        e1b_channel_process(&ch, buf + (k - 1) * code_sp,
                           (double)k * E1B_E1_CODE_PERIOD);
        if (e1b_channel_wants_acq(&ch))
            e1b_channel_admit_acquisition(&ch);
    }

    /* ---- 5. verify decoded ephemeris ---- */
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
        if (e->toe.week != 1234)
            { printf("  FAIL: week %u != 1234\n", e->toe.week); ok = 0; }
        if (e->toe.sec != 36000)
            { printf("  FAIL: toe %u != 36000\n", e->toe.sec); ok = 0; }
        if (fabs(e->A - 29600000.0) > 1.0)
            { printf("  FAIL: a %.1f\n", e->A); ok = 0; }
        if (fabs(e->ecc - 1.5e-4) > 1e-9)
            { printf("  FAIL: ecc %.3e\n", e->ecc); ok = 0; }
        if (fabs(e->inc0 - 0.96) > 1e-9)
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
