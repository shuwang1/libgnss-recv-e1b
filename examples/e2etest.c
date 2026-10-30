/*
 * e2etest — full-chain hermetic test: synthesize a Galileo E1-B signal that
 * carries a real I/NAV ephemeris (words 1-5), run it through acquisition ->
 * tracking -> I/NAV decode, and verify the receiver recovers a valid ephemeris
 * matching the injected orbit/clock. No recording needed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "channel.h"
#include "signal.h"
#include "constants.h"
#include "inav.h"

static uint64_t rng = 0xdeadbeefcafef00dULL;
static double urand(void) { rng ^= rng<<13; rng ^= rng>>7; rng ^= rng<<17;
    return (double)(rng>>11)/(double)(1ULL<<53); }
static double gauss(void) { double u1=urand(),u2=urand(); if(u1<1e-12)u1=1e-12;
    return sqrt(-2.0*log(u1))*cos(2.0*M_PI*u2); }

static void sample_eph(ephem_t *e)
{
    e1b_ephemeris_init(e, 12);
    e->iode=42; e->toe.sec=36000; e->toc.sec=36000; e->toe.week=1234; e->tow=36030;
    e->sqrtA=sqrt(29600000.0); e->A=29600000.0; e->ecc=1.5e-4; e->inc0=0.96; e->M0=0.5;
    e->OMG0=0.3; e->aop=-1.0; e->OMGd=-5.0e-9; e->deltan=2.6e-9;
    e->cuc=1.0e-6; e->cus=2.0e-6; e->crc=110.0; e->crs=50.0;
    e->cic=1.0e-7; e->cis=-1.0e-7; e->idot=1.0e-10;
    e->af[0]=1.0e-4; e->af[1]=1.0e-12; e->af[2]=0.0; e->tgd[0]=5.0e-9;
    e->ai0=80.25; e->ai1=-0.34; e->ai2=0.005; e->iono_storm=0x05;
}

int main(void)
{
    const double fs = 4.092e6, fi = 0.0;
    const int prn = 12;
    const double doppler = -800.0;
    const double duration = 36.0;
    const double amp = 1.0, noise_sigma = 0.22;

    ephem_t src; sample_eph(&src);

    /* Build a continuous I/NAV symbol stream: words 1-5, several reps. */
    const int reps = 4;
    int stream_len = reps * 5 * 500;
    uint8_t *stream = (uint8_t *)malloc((size_t)stream_len);
    int si = 0;
    for (int rep = 0; rep < reps; rep++)
        for (uint8_t wt = 1; wt <= 5; wt++) {
            e1b_inav_word_t w; e1b_inav_encode_word(&src, wt, &w);
            e1b_inav_encode_page(&w, stream + si);
            si += 500;
        }

    e1b_signal_e1b_t sig;
    e1b_signal_e1b_init(&sig, prn);
    int code_sp = (int)(fs * E1B_E1_CODE_PERIOD);
    long total_periods = (long)(duration / E1B_E1_CODE_PERIOD);
    long total = total_periods * code_sp;
    Complex_f_t *buf = (Complex_f_t *)malloc((size_t)total * sizeof(Complex_f_t));
    if (!buf) { printf("alloc FAIL (%ld samples)\n", total); return 1; }

    const double fc = E1B_L1_HZ;
    const double subchip_rate = E1B_E1_SUBCHIP_RATE * (1.0 + doppler / fc);
    for (long n = 0; n < total; n++) {
        double t = (double)n / fs;
        double chip = subchip_rate * t;                 /* sub-chips elapsed  */
        long period_idx = (long)floor(chip / E1B_E1_CODE_LEN);
        long idx = ((long)floor(chip)) % E1B_E1_CODE_LEN;
        if (idx < 0) idx += E1B_E1_CODE_LEN;
        uint8_t s = stream[period_idx % stream_len];
        double d = s ? 1.0 : -1.0;                       /* data symbol -> +/-1 */
        double c = d * sig.code[idx];
        double ph = 2.0 * M_PI * (fi + doppler) * t;
        buf[n] = e1b_cf((float)(amp*c*cos(ph) + noise_sigma*gauss()),
                       (float)(amp*c*sin(ph) + noise_sigma*gauss()));
    }

    E1B_Channel_t ch;
    e1b_channel_init(&ch, prn, fs, fi, false, true, 0);
    e1b_channel_admit_acquisition(&ch);

    for (long k = 1; k < total_periods; k++) {
        e1b_channel_process(&ch, buf + (k - 1) * code_sp, (double)k * E1B_E1_CODE_PERIOD);
        if (e1b_channel_wants_acq(&ch)) e1b_channel_admit_acquisition(&ch);
    }

    const ephem_t *e = &ch.nav.eph;
    printf("\n== E2E E1-B PRN%d (dopp=%.0f, %.0fs) ==\n", prn, doppler, duration);
    printf("  cn0=%.1f  words_ok=%lu  eph_pages=%d/5  mask=0x%02x  valid=%d  anchored=%d\n",
           ch.trk.cn0, ch.nav.words_ok, e1b_ephemeris_pages(e),
           e->eph_mask, e1b_ephemeris_is_valid(e), ch.nav.has_anchor);
    printf("  preamble_hits=%lu  crc_attempts=%lu  crc_ok=%lu  crc_fail=%lu  parts_even=%lu  parts_odd_orphan=%lu\n",
           (unsigned long)ch.nav.preamble_hits,
           (unsigned long)ch.nav.crc_attempts,
           (unsigned long)ch.nav.crc_ok,
           (unsigned long)ch.nav.crc_fail,
           (unsigned long)ch.nav.parts_even,
           (unsigned long)ch.nav.parts_odd_orphan);

    int ok = 1;
    if (!e1b_ephemeris_is_valid(e)) { printf("  FAIL: no valid ephemeris\n"); ok = 0; }
    else {
        if (e->toe.week != src.toe.week) { printf("  FAIL: week %u != %u\n", e->toe.week, src.toe.week); ok = 0; }
        if (e->toe.sec != src.toe.sec)   { printf("  FAIL: toe %.0f != %.0f\n", e->toe.sec, src.toe.sec); ok = 0; }
        if (fabs(e->A - src.A) > 1.0)     { printf("  FAIL: a %.1f\n", e->A); ok = 0; }
        if (fabs(e->ecc - src.ecc) > 1e-9){ printf("  FAIL: ecc %.3e\n", e->ecc); ok = 0; }
        if (fabs(e->inc0 - src.inc0) > 1e-9)  { printf("  FAIL: i0 %.6f\n", e->inc0); ok = 0; }
        if (e->OMGd >= 0.0)            { printf("  FAIL: omg_dot sign\n"); ok = 0; }
        if (!ch.nav.has_anchor)           { printf("  FAIL: no tx anchor\n"); ok = 0; }
    }
    printf("== %s ==\n", ok ? "PASS" : "FAIL");

    e1b_channel_free(&ch);
    free(buf); free(stream);
    return ok ? 0 : 1;
}
