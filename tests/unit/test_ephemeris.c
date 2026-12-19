#include "unity.h"
#include "ephemeris.h"
#include <string.h>
#include <math.h>

void setUp(void) {}
void tearDown(void) {}

void test_init_zeroes(void) {
    ephem_t e;
    memset(&e, 0xFF, sizeof(e));
    e1b_ephemeris_init(&e, 12);
    TEST_ASSERT_EQUAL_INT(12, e.svid);
    TEST_ASSERT_EQUAL_UINT8(0, e.eph_mask);
    TEST_ASSERT_TRUE(e.A == 0.0);
    TEST_ASSERT_TRUE(e.ecc == 0.0);
    TEST_ASSERT_TRUE(e.af[0] == 0.0);
    TEST_ASSERT_FALSE(e.ggto_valid);
    TEST_ASSERT_FALSE(e.gal_iono_valid);
}

void test_pages_empty(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    TEST_ASSERT_EQUAL_INT(0, e1b_ephemeris_pages(&e));
}

void test_pages_count(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    e.eph_mask = 0;
    TEST_ASSERT_EQUAL_INT(0, e1b_ephemeris_pages(&e));
    e.eph_mask = (1u << 1);
    TEST_ASSERT_EQUAL_INT(1, e1b_ephemeris_pages(&e));
    e.eph_mask = (1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<5);
    TEST_ASSERT_EQUAL_INT(5, e1b_ephemeris_pages(&e));
    e.eph_mask = 0xFF;
    TEST_ASSERT_EQUAL_INT(8, e1b_ephemeris_pages(&e));
}

void test_is_valid_rejects_zero(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_accepts_plausible(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 12);
    e.ts_sec  = 1.0;          /* must be non-zero */
    e.toe.week    = 1234;         /* must be non-zero */
    e.sqrtA   = sqrt(29600000.0);
    e.ecc     = 1.5e-4;
    e.inc0      = 0.96;
    e.OMGd = -5.0e-9;
    e.af[0]      = 1.0e-4;
    e.eph_mask = (1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<5);
    TEST_ASSERT_TRUE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_small_a(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.toe.week = 100;
    e.sqrtA = sqrt(10000000.0);
    e.ecc = 0.01; e.inc0 = 0.9; e.OMGd = -5e-9; e.af[0] = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_high_ecc(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.toe.week = 100;
    e.sqrtA = sqrt(29600000.0); e.ecc = 0.8;
    e.inc0 = 0.9; e.OMGd = -5e-9; e.af[0] = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_zero_i0(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.toe.week = 100;
    e.sqrtA = sqrt(29600000.0); e.ecc = 0.01;
    e.inc0 = 0.0; e.OMGd = -5e-9; e.af[0] = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_zero_week(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.toe.week = 0;
    e.sqrtA = sqrt(29600000.0); e.ecc = 0.01;
    e.inc0 = 0.9; e.OMGd = -5e-9; e.af[0] = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}


void test_age_boundaries_and_wrap(void) {
    ephem_t e;
    e1b_ephemeris_init(&e, 5);
    e.toe.week = 100;
    e.toe.sec = 604700.0;

    TEST_ASSERT_TRUE(e1b_ephemeris_age_acceptable(&e, 100, 604700.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, e1b_ephemeris_age_s(&e, 100, 604700.0));

    /* Exactly +10800 s across the week rollover is still accepted. */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 10800.0,
                              e1b_ephemeris_age_s(&e, 101, 10700.0));
    TEST_ASSERT_TRUE(e1b_ephemeris_age_acceptable(&e, 101, 10700.0));
    TEST_ASSERT_FALSE(e1b_ephemeris_age_acceptable(&e, 101, 10700.001));

    /* Negative half-week age boundary. */
    ephem_t n = e;
    n.toe.week = 100;
    n.toe.sec = 10800.0;
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -10800.0,
                              e1b_ephemeris_age_s(&n, 100, 0.0));
    TEST_ASSERT_TRUE(e1b_ephemeris_age_acceptable(&n, 100, 0.0));
    TEST_ASSERT_FALSE(e1b_ephemeris_age_acceptable(&n, 100, -0.001));

    /* Wrapped age across the week boundary stays small. */
    ephem_t w = e;
    w.toe.week = 100;
    w.toe.sec = 100.0;
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -900.0,
                              e1b_ephemeris_age_s(&w, 99, 604000.0));
    TEST_ASSERT_TRUE(e1b_ephemeris_age_acceptable(&w, 99, 604000.0));

    TEST_ASSERT_TRUE(isnan(e1b_ephemeris_age_s(&e, 100, NAN)));
    TEST_ASSERT_FALSE(e1b_ephemeris_age_acceptable(&e, 100, NAN));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_init_zeroes);
    RUN_TEST(test_pages_empty);
    RUN_TEST(test_pages_count);
    RUN_TEST(test_is_valid_rejects_zero);
    RUN_TEST(test_is_valid_accepts_plausible);
    RUN_TEST(test_is_valid_rejects_small_a);
    RUN_TEST(test_is_valid_rejects_high_ecc);
    RUN_TEST(test_is_valid_rejects_zero_i0);
    RUN_TEST(test_is_valid_rejects_zero_week);
    RUN_TEST(test_age_boundaries_and_wrap);
    return UNITY_END();
}
