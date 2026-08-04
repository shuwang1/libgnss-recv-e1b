/*
 * inavtest — unit tests for the Galileo I/NAV decoder: FEC round-trip,
 * interleaver invertibility, CRC self-consistency, streaming word recovery under
 * all carrier ambiguities, and full ephemeris encode->decode.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "inav.h"
#include "constants.h"
#include "viterbi.h"

static int fails = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL: %s\n", msg); fails++; } } while (0)

static void test_fec_roundtrip(void)
{
    uint8_t data[114];
    for (int i = 0; i < 114; i++) data[i] = ((i * 37 + 11) % 7 < 3);
    uint8_t padded[120]; memcpy(padded, data, 114); memset(padded + 114, 0, 6);
    uint8_t coded[240]; e1b_inav_conv_encode(padded, 120, 1, coded);
    uint8_t inter[240]; e1b_inav_interleave(coded, inter);
    inter[3] ^= 1; inter[57] ^= 1; inter[199] ^= 1;   /* channel errors */
    uint8_t deint[240]; e1b_inav_deinterleave(inter, deint);
    uint8_t dec[120]; inav_viterbi_hamming_decode(deint, 120, dec);
    CHECK(memcmp(dec, data, 114) == 0, "viterbi must recover data through 3 errors");
}

static void test_interleave_inverts(void)
{
    uint8_t x[240], a[240], b[240];
    for (int i = 0; i < 240; i++) x[i] = ((i * 37 + 11) % 7 < 3);
    e1b_inav_interleave(x, a);
    e1b_inav_deinterleave(a, b);
    CHECK(memcmp(b, x, 240) == 0, "deinterleave(interleave(x)) == x");
    CHECK(memcmp(a, x, 240) != 0, "interleave actually permutes");
}

static void test_crc_self_consistent(void)
{
    uint8_t data[196];
    for (int i = 0; i < 172; i++) data[i] = ((i * 3) % 2);
    uint32_t crc = crc24_calcq_bits(data, 172);
    for (int k = 0; k < 24; k++) data[172 + k] = (crc >> (23 - k)) & 1;
    CHECK(crc24_calcq_bits(data, 196) == 0, "CRC over (msg||crc) is zero");
}

static void test_streaming_all_ambiguities(void)
{
    /* build a word type 4 with arbitrary data */
    e1b_inav_word_t w; memset(&w, 0, sizeof(w));
    w.word_type = 4;
    for (int k = 0; k < 6; k++) w.bits[k] = (4u >> (5 - k)) & 1;
    for (int k = 6; k < 128; k++) w.bits[k] = ((k * 5 + 1) % 3 == 0);

    uint8_t page[500];
    e1b_inav_encode_page(&w, page);

    for (int invert = 0; invert < 2; invert++)
        for (int half = 0; half < 2; half++) {
            e1b_inav_t nav; e1b_inav_init(&nav, 1);
            int found = 0;
            for (int k = 0; k < 500; k++) {
                uint8_t flip = (uint8_t)(half & (k & 1));
                uint8_t s = page[k] ^ (uint8_t)invert ^ flip;
                /* feed as a "prompt": +1 -> sym 1, -1 -> sym 0 */
                double pr = s ? 1.0 : -1.0;
                int wt = e1b_inav_feed(&nav, pr, 1.0, 1.0);
                if (wt) found = wt;
            }
            char msg[64]; snprintf(msg, sizeof(msg), "decode word invert=%d half=%d", invert, half);
            CHECK(found == 4, msg);
        }
}

static void sample_eph(ephem_t *e)
{
    e1b_ephemeris_init(e, 1);
    e->iode = 42; e->toe.sec = 36000; e->toc.sec = 36000; e->toe.week = 1234; e->tow = 36030;
    e->sqrtA = sqrt(29600000.0); e->A = 29600000.0; e->ecc = 1.5e-4; e->inc0 = 0.96; e->M0 = 0.5;
    e->OMG0 = 0.3; e->aop = -1.0; e->OMGd = -5.0e-9; e->deltan = 2.6e-9;
    e->cuc = 1.0e-6; e->cus = 2.0e-6; e->crc = 110.0; e->crs = 50.0;
    e->cic = 1.0e-7; e->cis = -1.0e-7; e->idot = 1.0e-10;
    e->af[0] = 1.0e-4; e->af[1] = 1.0e-12; e->af[2] = 0.0; e->tgd[0] = 5.0e-9;
    e->ai0 = 80.25; e->ai1 = -0.34; e->ai2 = 0.005; e->iono_storm = 0x05;
}

static void test_full_ephemeris_roundtrip(void)
{
    ephem_t src; sample_eph(&src);
    e1b_inav_t nav; e1b_inav_init(&nav, 1);
    int words = 0;
    for (int rep = 0; rep < 2; rep++)
        for (uint8_t wt = 1; wt <= 5; wt++) {
            e1b_inav_word_t w; e1b_inav_encode_word(&src, wt, &w);
            uint8_t page[500]; e1b_inav_encode_page(&w, page);
            for (int k = 0; k < 500; k++)
                if (e1b_inav_feed(&nav, page[k] ? 1.0 : -1.0, 1.0, 1.0)) words++;
        }
    CHECK(words == 10, "two reps of word types 1-5 decode");
    nav.eph.ts_sec = 1.0;
    CHECK(e1b_ephemeris_is_valid(&nav.eph), "round-tripped ephemeris is valid");
    CHECK(nav.eph.toe.week == 1234, "week");
    CHECK(nav.eph.toe.sec == 36000, "toe");
    CHECK(nav.eph.tow == 36030, "tow");
    CHECK(fabs(nav.eph.A - src.A) < 1.0, "a");
    CHECK(fabs(nav.eph.ecc - src.ecc) < 1e-9, "ecc");
    CHECK(fabs(nav.eph.inc0 - src.inc0) < 1e-9, "i0");
    CHECK(fabs(nav.eph.M0 - src.M0) < 1e-9, "m0");
    CHECK(nav.eph.OMGd < 0.0, "omg_dot sign");
    CHECK(fabs(nav.eph.af[0] - src.af[0]) < 1e-9, "f0");
    CHECK(nav.eph.iono_storm == 0x05, "iono_storm reversed field");
}

int main(void)
{
    printf("== inavtest ==\n");
    test_fec_roundtrip();
    test_interleave_inverts();
    test_crc_self_consistent();
    test_streaming_all_ambiguities();
    test_full_ephemeris_roundtrip();
    printf("== %s (%d failures) ==\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
