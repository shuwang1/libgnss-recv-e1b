#include "unity.h"
#include "inav.h"
#include "viterbi.h"
#include "ephemeris.h"
#include <string.h>
#include <math.h>

void setUp(void) {}
void tearDown(void) {}

/* ---- CRC-24Q ---- */

void test_crc24q_zeros(void) {
    uint8_t bits[196];
    memset(bits, 0, sizeof(bits));
    TEST_ASSERT_EQUAL_UINT32(0, crc24_calcq_bits(bits, 196));
}

void test_crc24q_deterministic(void) {
    uint8_t bits[196];
    for (int i = 0; i < 196; i++)
        bits[i] = (uint8_t)((i * 31 + 17) % 3 == 0);
    uint32_t crc1 = crc24_calcq_bits(bits, 196);
    uint32_t crc2 = crc24_calcq_bits(bits, 196);
    TEST_ASSERT_EQUAL_UINT32(crc1, crc2);
    TEST_ASSERT_NOT_EQUAL(0, crc1);
}

void test_crc24q_single_bit_sensitivity(void) {
    uint8_t bits[196];
    memset(bits, 0, sizeof(bits));
    bits[0] = 1;
    uint32_t crc_a = crc24_calcq_bits(bits, 196);
    bits[0] = 0; bits[1] = 1;
    uint32_t crc_b = crc24_calcq_bits(bits, 196);
    TEST_ASSERT_NOT_EQUAL(crc_a, crc_b);
}

/* ---- convolutional encoder ---- */

void test_conv_encode_rate(void) {
    uint8_t bits[120], out[240];
    memset(bits, 0, sizeof(bits));
    bits[0] = 1;
    e1b_inav_conv_encode(bits, 120, 1, out);
    TEST_ASSERT_TRUE(out[0] != 0 || out[1] != 0);
}

void test_conv_encode_g2_inv(void) {
    uint8_t bits[8] = {1,0,0,0,0,0,0,0};
    uint8_t out_inv[16], out_noinv[16];
    e1b_inav_conv_encode(bits, 8, 1, out_inv);
    e1b_inav_conv_encode(bits, 8, 0, out_noinv);
    for (int i = 0; i < 8; i++)
        TEST_ASSERT_EQUAL_UINT8(out_inv[2*i+1] ^ 1, out_noinv[2*i+1]);
    for (int i = 0; i < 8; i++)
        TEST_ASSERT_EQUAL_UINT8(out_inv[2*i], out_noinv[2*i]);
}

/* ---- interleaver ---- */

void test_interleave_deinterleave_roundtrip(void) {
    uint8_t in[240], interleaved[240], out[240];
    for (int i = 0; i < 240; i++)
        in[i] = (uint8_t)(i & 1);
    e1b_inav_interleave(in, interleaved);
    e1b_inav_deinterleave(interleaved, out);
    TEST_ASSERT_EQUAL_MEMORY(in, out, 240);
}

void test_interleave_permutes(void) {
    uint8_t in[240], out[240];
    for (int i = 0; i < 240; i++) in[i] = (uint8_t)i;
    e1b_inav_interleave(in, out);
    int diffs = 0;
    for (int i = 0; i < 240; i++)
        if (in[i] != out[i]) diffs++;
    TEST_ASSERT_TRUE(diffs > 100);
}

/* ---- Viterbi decoder ---- */

void test_viterbi_roundtrip_no_errors(void) {
    /* 114 data bits + 6 tail zeros (encoder flush), matching I/NAV framing */
    uint8_t bits[120], encoded[240], decoded[120];
    for (int i = 0; i < 114; i++)
        bits[i] = (uint8_t)((i * 7 + 3) & 1);
    memset(bits + 114, 0, 6);  /* tail bits */
    e1b_inav_conv_encode(bits, 120, 1, encoded);
    inav_viterbi_hamming_decode(encoded, 120, decoded);
    TEST_ASSERT_EQUAL_MEMORY(bits, decoded, 120);
}

void test_viterbi_corrects_errors(void) {
    uint8_t bits[120], encoded[240], decoded[120];
    memset(bits, 0, sizeof(bits));
    bits[0] = 1; bits[10] = 1; bits[50] = 1;
    e1b_inav_conv_encode(bits, 120, 1, encoded);
    encoded[0] ^= 1;
    encoded[21] ^= 1;
    encoded[101] ^= 1;
    inav_viterbi_hamming_decode(encoded, 120, decoded);
    TEST_ASSERT_EQUAL_MEMORY(bits, decoded, 120);
}

/* ---- encode_word / encode_page ---- */

void test_encode_word_type_field(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 12);
    e.A = 29600000.0; e.ecc = 1.5e-4; e.inc0 = 0.96;
    e.M0 = 0.5; e.OMG0 = 0.3; e.aop = -1.0;
    e.OMGd = -5e-9; e.deltan = 2.6e-9;
    e.af[0] = 1e-4; e.toe.sec = 36000; e.toc.sec = 36000;

    for (uint8_t wt = 1; wt <= 5; wt++) {
        e1b_inav_word_t w;
        e1b_inav_encode_word(&e, wt, &w);
        TEST_ASSERT_EQUAL_UINT8(wt, w.word_type);
        uint32_t wt_bits = 0;
        for (int i = 0; i < 6; i++)
            wt_bits = (wt_bits << 1) | w.bits[i];
        TEST_ASSERT_EQUAL_UINT32(wt, wt_bits);
    }
}

void test_encode_page_preamble(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 12);
    e.A = 29600000.0; e.ecc = 1.5e-4; e.inc0 = 0.96;
    e.af[0] = 1e-4; e.toe.sec = 36000; e.toc.sec = 36000;

    e1b_inav_word_t w;
    e1b_inav_encode_word(&e, 1, &w);
    uint8_t page[500];
    e1b_inav_encode_page(&w, page);

    static const uint8_t preamble[10] = {0,1,0,1,1,0,0,0,0,0};
    TEST_ASSERT_EQUAL_MEMORY(preamble, page, 10);
    TEST_ASSERT_EQUAL_MEMORY(preamble, page + 250, 10);
}

void test_encode_decode_word_roundtrip(void) {
    ephem_t src;
    e1b_ephemeris_init(&src, 12);
    src.iode = 42; src.toe.sec = 36000; src.toc.sec = 36000;
    src.sqrtA = sqrt(29600000.0); src.A = 29600000.0; src.ecc = 1.5e-4; src.inc0 = 0.96;
    src.M0 = 0.5; src.OMG0 = 0.3; src.aop = -1.0;
    src.OMGd = -5e-9; src.deltan = 2.6e-9;
    src.cuc = 1e-6; src.cus = 2e-6; src.crc = 110.0; src.crs = 50.0;
    src.cic = 1e-7; src.cis = -1e-7; src.idot = 1e-10;
    src.af[0] = 1e-4; src.af[1] = 1e-12; src.af[2] = 0.0;

    ephem_t dst;
    e1b_ephemeris_init(&dst, 12);

    for (uint8_t wt = 1; wt <= 5; wt++) {
        e1b_inav_word_t w;
        e1b_inav_encode_word(&src, wt, &w);
        e1b_inav_decode_ephemeris_word(&dst, &w);
    }

    TEST_ASSERT_EQUAL_UINT32(src.iode, dst.iode);
    TEST_ASSERT_EQUAL_UINT32(src.toe.sec, dst.toe.sec);
    TEST_ASSERT_EQUAL_UINT32(src.toc.sec, dst.toc.sec);
    TEST_ASSERT_TRUE(fabs(dst.A - src.A) < 1.0);
    TEST_ASSERT_TRUE(fabs(dst.ecc - src.ecc) < 1e-9);
    TEST_ASSERT_TRUE(fabs(dst.inc0 - src.inc0) < 1e-9);
    TEST_ASSERT_TRUE(fabs(dst.af[0] - src.af[0]) < 1e-9);
}

/* ---- B(ii): nav decode health counters ----
 * A valid page is 500 symbols: two 250-symbol page-parts, so one word. The
 * counters must account for every symbol and every stage, because their whole
 * purpose is to say *where* a decode died. If the perfect case does not score at
 * the good end, they have no dynamic range and cannot convict anything. */
static void nav_health_fixture(e1b_inav_t *nav, uint8_t page500[500]) {
    ephem_t e;
    e1b_ephemeris_init(&e, 12);
    e.iode = 42; e.sqrtA = sqrt(29600000.0); e.A = 29600000.0;
    e.ecc = 1.5e-4; e.inc0 = 0.96; e.M0 = 0.5; e.OMG0 = 0.3; e.aop = -1.0;
    e.OMGd = -5e-9; e.deltan = 2.6e-9; e.af[0] = 1e-4;
    e.toe.sec = 36000; e.toc.sec = 36000; e.toe.week = 1234; e.tow = 36030;

    e1b_inav_word_t w;
    e1b_inav_encode_word(&e, 1, &w);
    e1b_inav_encode_page(&w, page500);
    e1b_inav_init(nav, 12);
}

void test_nav_health_counters_on_a_valid_page(void) {
    e1b_inav_t nav;
    uint8_t page[500];
    nav_health_fixture(&nav, page);

    int got = 0;
    for (int i = 0; i < 500; i++)
        got = e1b_inav_feed(&nav, page[i] ? 1.0 : -1.0, 1.0 + i * 4e-3, 0.0);

    TEST_ASSERT_EQUAL_INT(1, got);                    /* word type 1 completed */
    TEST_ASSERT_EQUAL_UINT(500, nav.symbols_fed);     /* co-located emitter ran */
    TEST_ASSERT_EQUAL_UINT(2, nav.preamble_hits);     /* one per page-part */
    TEST_ASSERT_EQUAL_UINT(2, nav.n_hits);
    TEST_ASSERT_EQUAL_UINT(250, nav.hit_idx[0]);      /* window fills at symbol 250 */
    TEST_ASSERT_EQUAL_UINT(500, nav.hit_idx[1]);      /* next part exactly 250 later */
    TEST_ASSERT_FALSE(nav.hits_truncated);
    TEST_ASSERT_EQUAL_UINT(1, nav.parts_even);
    TEST_ASSERT_EQUAL_UINT(0, nav.parts_odd_orphan);
    TEST_ASSERT_EQUAL_UINT(1, nav.crc_attempts);
    TEST_ASSERT_EQUAL_UINT(1, nav.crc_ok);
    TEST_ASSERT_EQUAL_UINT(0, nav.crc_fail);
    TEST_ASSERT_EQUAL_UINT(0, nav.crc_fail_after_ok);
    TEST_ASSERT_EQUAL_UINT(nav.words_ok, nav.crc_ok); /* documented invariant */
}

/* Both preambles left intact, the FEC payloads wrecked: the counters must show
 * that pages were framed and then rejected, rather than reporting zeros that
 * could equally mean "never fed". Every 3rd payload symbol is flipped (~33%):
 * at every 16th (~15 flips per 240-symbol part, 6.25%) the K=7 r=1/2 Viterbi
 * still corrected the whole page and this arm asserted 0 words against a real 1. */
void test_nav_health_counters_explain_a_corrupted_page(void) {
    e1b_inav_t nav;
    uint8_t page[500];
    nav_health_fixture(&nav, page);

    for (int part = 0; part < 2; part++)
        for (int k = 12; k < 250; k += 3)
            page[part * 250 + k] ^= 1;

    for (int i = 0; i < 500; i++)
        e1b_inav_feed(&nav, page[i] ? 1.0 : -1.0, 1.0 + i * 4e-3, 0.0);

    TEST_ASSERT_EQUAL_UINT(500, nav.symbols_fed);
    TEST_ASSERT_EQUAL_UINT(0, nav.words_ok);
    TEST_ASSERT_EQUAL_UINT(0, nav.crc_ok);
    TEST_ASSERT_EQUAL_UINT(nav.words_ok, nav.crc_ok);
    TEST_ASSERT_TRUE(nav.preamble_hits > 0);
    /* the counters must name the stage that failed, not just record nothing */
    TEST_ASSERT_TRUE(nav.crc_fail > 0 || nav.parts_odd_orphan > 0);
}

void test_nav_health_crc_failure_after_valid_word(void) {
    e1b_inav_t nav;
    uint8_t page[500];
    nav_health_fixture(&nav, page);

    for (int i = 0; i < 500; i++)
        e1b_inav_feed(&nav, page[i] ? 1.0 : -1.0, 1.0 + i * 4e-3, 0.0);
    TEST_ASSERT_EQUAL_UINT(1, nav.crc_ok);

    for (int part = 0; part < 2; part++)
        for (int k = 12; k < 250; k += 3)
            page[part * 250 + k] ^= 1;
    for (int i = 0; i < 500; i++)
        e1b_inav_feed(&nav, page[i] ? 1.0 : -1.0, 3.0 + i * 4e-3, 0.0);

    TEST_ASSERT_EQUAL_UINT(1, nav.crc_ok);
    TEST_ASSERT_TRUE(nav.crc_fail > 0);
    TEST_ASSERT_EQUAL_UINT(nav.crc_fail, nav.crc_fail_after_ok);
}

/* Control arm for the spacing statistic. A stream with no I/NAV in it still
 * produces preamble matches, because a 10-symbol pattern has a ~4 x 2^-10
 * false-alarm rate per tested window position. Those hits must NOT sit
 * E1B_INAV_PAGE_PART_SYMBOLS apart, or d250 could not convict anything. A
 * deterministic LCG, so the counts are reproducible rather than sampled. */
void test_nav_health_hit_spacing_separates_noise_from_framing(void) {
    e1b_inav_t nav;
    e1b_inav_init(&nav, 12);
    uint32_t s = 12345u;
    for (int i = 0; i < 20000; i++) {
        s = s * 1103515245u + 12345u;
        e1b_inav_feed(&nav, ((s >> 16) & 1u) ? 1.0 : -1.0, 1.0 + i * 4e-3, 0.0);
    }
    TEST_ASSERT_EQUAL_UINT(20000, nav.symbols_fed);   /* it really was fed */
    TEST_ASSERT_TRUE(nav.n_hits > 0);                 /* false alarms do occur */
    TEST_ASSERT_EQUAL_UINT(0, nav.words_ok);
    TEST_ASSERT_EQUAL_UINT(0, nav.crc_ok);
    unsigned long d250 = 0;
    for (unsigned k = 1; k < nav.n_hits; k++)
        if ((unsigned long)nav.hit_idx[k] - nav.hit_idx[k - 1]
                == E1B_INAV_PAGE_PART_SYMBOLS) d250++;
    TEST_ASSERT_EQUAL_UINT(0, d250);                  /* noise never mimics the cadence */
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_nav_health_hit_spacing_separates_noise_from_framing);
    RUN_TEST(test_crc24q_zeros);
    RUN_TEST(test_crc24q_deterministic);
    RUN_TEST(test_crc24q_single_bit_sensitivity);
    RUN_TEST(test_conv_encode_rate);
    RUN_TEST(test_conv_encode_g2_inv);
    RUN_TEST(test_interleave_deinterleave_roundtrip);
    RUN_TEST(test_interleave_permutes);
    RUN_TEST(test_viterbi_roundtrip_no_errors);
    RUN_TEST(test_viterbi_corrects_errors);
    RUN_TEST(test_encode_word_type_field);
    RUN_TEST(test_encode_page_preamble);
    RUN_TEST(test_encode_decode_word_roundtrip);
    RUN_TEST(test_nav_health_counters_on_a_valid_page);
    RUN_TEST(test_nav_health_counters_explain_a_corrupted_page);
    RUN_TEST(test_nav_health_crc_failure_after_valid_word);
    return UNITY_END();
}
