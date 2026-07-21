#include "unity.h"
#include "ephemeris.h"
#include <string.h>
#include <math.h>

void setUp(void) {}
void tearDown(void) {}

void test_init_zeroes(void) {
    e1b_ephemeris_t e;
    memset(&e, 0xFF, sizeof(e));
    e1b_ephemeris_init(&e, 12);
    TEST_ASSERT_EQUAL_INT(12, e.prn);
    TEST_ASSERT_EQUAL_UINT8(0, e.eph_mask);
    TEST_ASSERT_TRUE(e.a == 0.0);
    TEST_ASSERT_TRUE(e.ecc == 0.0);
    TEST_ASSERT_TRUE(e.f0 == 0.0);
    TEST_ASSERT_FALSE(e.ggto_valid);
    TEST_ASSERT_FALSE(e.gal_iono_valid);
}

void test_pages_empty(void) {
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 1);
    TEST_ASSERT_EQUAL_INT(0, e1b_ephemeris_pages(&e));
}

void test_pages_count(void) {
    e1b_ephemeris_t e;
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
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 1);
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_accepts_plausible(void) {
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 12);
    e.ts_sec  = 1.0;          /* must be non-zero */
    e.week    = 1234;         /* must be non-zero */
    e.a       = 29600000.0;
    e.ecc     = 1.5e-4;
    e.i0      = 0.96;
    e.omg_dot = -5.0e-9;
    e.f0      = 1.0e-4;
    e.eph_mask = (1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<5);
    TEST_ASSERT_TRUE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_small_a(void) {
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.week = 100;
    e.a = 10000000.0;
    e.ecc = 0.01; e.i0 = 0.9; e.omg_dot = -5e-9; e.f0 = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_high_ecc(void) {
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.week = 100;
    e.a = 29600000.0; e.ecc = 0.8;
    e.i0 = 0.9; e.omg_dot = -5e-9; e.f0 = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_zero_i0(void) {
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.week = 100;
    e.a = 29600000.0; e.ecc = 0.01;
    e.i0 = 0.0; e.omg_dot = -5e-9; e.f0 = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
}

void test_is_valid_rejects_zero_week(void) {
    e1b_ephemeris_t e;
    e1b_ephemeris_init(&e, 1);
    e.ts_sec = 1.0; e.week = 0;
    e.a = 29600000.0; e.ecc = 0.01;
    e.i0 = 0.9; e.omg_dot = -5e-9; e.f0 = 1e-4;
    TEST_ASSERT_FALSE(e1b_ephemeris_is_valid(&e));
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
    return UNITY_END();
}
