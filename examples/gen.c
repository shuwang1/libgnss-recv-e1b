/*
 * gen — generate a synthetic multi-SV Galileo E1-B 2xf32 IQ recording
 * carrying real I/NAV ephemerides. For testing the receiver/CLI end to end.
 *
 * usage: gen <out.2xf32> [fs_hz] [seconds]
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "signal.h"
#include "constants.h"
#include "inav.h"

static uint64_t rng = 0x1234567890abcdefULL;
static double urand(void){ rng^=rng<<13; rng^=rng>>7; rng^=rng<<17;
    return (double)(rng>>11)/(double)(1ULL<<53); }
static double gauss(void){ double u1=urand(),u2=urand(); if(u1<1e-12)u1=1e-12;
    return sqrt(-2.0*log(u1))*cos(2.0*M_PI*u2); }

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <out.2xf32> [fs_hz] [seconds]\n", argv[0]); return 2; }
    const char *out = argv[1];
    double fs = argc > 2 ? atof(argv[2]) : 4.092e6;
    double seconds = argc > 3 ? atof(argv[3]) : 14.0;

    /* three SVs: PRN, Doppler(Hz), code-phase(chips), amplitude */
    struct { int prn; double dopp; double off; double amp; } svs[] = {
        { 3,  2100.0, 1000.0, 0.55 },
        {12,  -800.0, 3028.0, 0.50 },
        {19,  4300.0, 6000.0, 0.45 },
    };
    int nsv = 3;
    double noise_sigma = 0.12;

    ephem_t eph;
    e1b_ephemeris_init(&eph, 0);
    eph.iode=42; eph.toe.sec=36000; eph.toc.sec=36000; eph.toe.week=1234; eph.tow=36030;
    eph.A=29600000.0; eph.ecc=1.5e-4; eph.inc0=0.96; eph.M0=0.5;
    eph.OMG0=0.3; eph.aop=-1.0; eph.OMGd=-5.0e-9; eph.deltan=2.6e-9;
    eph.cuc=1e-6; eph.cus=2e-6; eph.crc=110.0; eph.crs=50.0;
    eph.cic=1e-7; eph.cis=-1e-7; eph.idot=1e-10;
    eph.af[0]=1e-4; eph.af[1]=1e-12; eph.tgd[0]=5e-9; eph.ai0=80.25;

    const int reps = 6;
    int stream_len = reps * 5 * 500;
    uint8_t *stream = malloc((size_t)stream_len);
    int si = 0;
    for (int r = 0; r < reps; r++)
        for (uint8_t wt = 1; wt <= 5; wt++) {
            e1b_inav_word_t w; e1b_inav_encode_word(&eph, wt, &w);
            e1b_inav_encode_page(&w, stream + si); si += 500;
        }

    e1b_signal_e1b_t sig[8];
    for (int i = 0; i < nsv; i++) e1b_signal_e1b_init(&sig[i], svs[i].prn);

    long total = (long)(seconds * fs);
    FILE *fp = fopen(out, "wb");
    if (!fp) { fprintf(stderr, "cannot open %s\n", out); return 1; }

    const double fc = E1B_L1_HZ;
    float *chunk = malloc(sizeof(float) * 2 * 65536);
    long done = 0;
    while (done < total) {
        long m = total - done; if (m > 65536) m = 65536;
        for (long j = 0; j < m; j++) {
            long n = done + j;
            double t = (double)n / fs;
            double re = 0.0, im = 0.0;
            for (int s = 0; s < nsv; s++) {
                double subrate = E1B_E1_SUBCHIP_RATE * (1.0 + svs[s].dopp / fc);
                double chip = subrate * t + svs[s].off * 2.0; /* off in chips -> sub-chips */
                long period_idx = (long)floor(chip / E1B_E1_CODE_LEN);
                long idx = ((long)floor(chip)) % E1B_E1_CODE_LEN; if (idx<0) idx+=E1B_E1_CODE_LEN;
                uint8_t sym = stream[((period_idx % stream_len)+stream_len)%stream_len];
                double d = sym ? 1.0 : -1.0;
                double c = d * sig[s].code[idx];
                double ph = 2.0*M_PI*svs[s].dopp*t;
                re += svs[s].amp * c * cos(ph);
                im += svs[s].amp * c * sin(ph);
            }
            re += noise_sigma * gauss();
            im += noise_sigma * gauss();
            chunk[2*j] = (float)re; chunk[2*j+1] = (float)im;
        }
        fwrite(chunk, sizeof(float), (size_t)(2*m), fp);
        done += m;
    }
    fclose(fp);
    free(chunk); free(stream);
    fprintf(stderr, "wrote %s: %ld samples, fs=%.3fMHz, %d SVs, %.1fs\n",
            out, total, fs/1e6, nsv, seconds);
    return 0;
}
