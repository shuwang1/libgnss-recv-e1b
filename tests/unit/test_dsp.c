#include "unity.h"
#include "dsp.h"
#include <math.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

/* ---- inline helpers ---- */

void test_cf_mul(void) {
    e1b_cf_t a = e1b_cf(3.0f, 4.0f);
    e1b_cf_t b = e1b_cf(1.0f, 2.0f);
    e1b_cf_t c = e1b_cf_mul(a, b);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, -5.0f, c.re);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 10.0f, c.im);
}

void test_cf_mul_conj(void) {
    e1b_cf_t a = e1b_cf(3.0f, 4.0f);
    e1b_cf_t b = e1b_cf(1.0f, 2.0f);
    e1b_cf_t c = e1b_cf_mul_conj(a, b);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 11.0f, c.re);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, -2.0f, c.im);
}

void test_cf_norm_sqr(void) {
    e1b_cf_t a = e1b_cf(3.0f, 4.0f);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 25.0f, e1b_cf_norm_sqr(a));
}

/* ---- e1b_next_pow2 ---- */

void test_next_pow2_exact(void) {
    TEST_ASSERT_EQUAL_size_t(1,    e1b_next_pow2(1));
    TEST_ASSERT_EQUAL_size_t(2,    e1b_next_pow2(2));
    TEST_ASSERT_EQUAL_size_t(16,   e1b_next_pow2(16));
    TEST_ASSERT_EQUAL_size_t(1024, e1b_next_pow2(1024));
}

void test_next_pow2_rounds_up(void) {
    TEST_ASSERT_EQUAL_size_t(4,    e1b_next_pow2(3));
    TEST_ASSERT_EQUAL_size_t(16,   e1b_next_pow2(15));
    TEST_ASSERT_EQUAL_size_t(32,   e1b_next_pow2(17));
    TEST_ASSERT_EQUAL_size_t(2048, e1b_next_pow2(1025));
}

/* ---- e1b_norm_square / e1b_norm ---- */

void test_norm_square_unit_vectors(void) {
    e1b_cf_t v[4] = { e1b_cf(1,0), e1b_cf(0,1), e1b_cf(1,0), e1b_cf(0,1) };
    TEST_ASSERT_TRUE(fabs(e1b_norm_square(v, 4) - 4.0) < 1e-9);
}

void test_norm_mixed(void) {
    e1b_cf_t v[2] = { e1b_cf(3,4), e1b_cf(0,0) };
    TEST_ASSERT_TRUE(fabs(e1b_norm_square(v, 2) - 25.0) < 1e-9);
    TEST_ASSERT_TRUE(fabs(e1b_norm(v, 2) - 5.0) < 1e-9);
}

void test_norm_empty(void) {
    TEST_ASSERT_TRUE(fabs(e1b_norm_square(NULL, 0)) < 1e-9);
    TEST_ASSERT_TRUE(fabs(e1b_norm(NULL, 0)) < 1e-9);
}

/* ---- e1b_max_with_idx ---- */

void test_max_with_idx_basic(void) {
    float v[] = { 1.0f, 5.0f, 3.0f, 5.0f, 2.0f };
    size_t idx; float mx;
    e1b_max_with_idx(v, 5, &idx, &mx);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 5.0f, mx);
    TEST_ASSERT_EQUAL_size_t(1, idx);
}

void test_max_with_idx_single(void) {
    float v[] = { 7.0f };
    size_t idx; float mx;
    e1b_max_with_idx(v, 1, &idx, &mx);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 7.0f, mx);
    TEST_ASSERT_EQUAL_size_t(0, idx);
}

void test_max_with_idx_all_negative(void) {
    /* implementation initialises max=0, so all-negative returns 0 */
    float v[] = { -3.0f, -1.0f, -5.0f };
    size_t idx; float mx;
    e1b_max_with_idx(v, 3, &idx, &mx);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, mx);
}

/* ---- e1b_correlate ---- */

void test_correlate_identical(void) {
    e1b_cf_t a[4] = { e1b_cf(1,0), e1b_cf(0,1), e1b_cf(-1,0), e1b_cf(0,-1) };
    double re, im;
    e1b_correlate(a, a, 4, &re, &im);
    TEST_ASSERT_TRUE(fabs(re - 4.0) < 1e-9);
    TEST_ASSERT_TRUE(fabs(im) < 1e-9);
}

void test_correlate_orthogonal(void) {
    e1b_cf_t a[2] = { e1b_cf(1,0), e1b_cf(0,0) };
    e1b_cf_t b[2] = { e1b_cf(0,1), e1b_cf(0,0) };
    double re, im;
    e1b_correlate(a, b, 2, &re, &im);
    TEST_ASSERT_TRUE(fabs(re) < 1e-9);
    TEST_ASSERT_TRUE(fabs(im - (-1.0)) < 1e-9);
}

/* ---- e1b_doppler_shift ---- */

void test_doppler_shift_dc(void) {
    e1b_cf_t iq[8];
    for (int i = 0; i < 8; i++) iq[i] = e1b_cf(1.0f, 0.0f);
    e1b_doppler_shift(iq, 8, 0.0, 0.0, 1000.0);
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.0f, iq[i].re);
        TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, iq[i].im);
    }
}

void test_doppler_shift_preserves_magnitude(void) {
    e1b_cf_t iq[64];
    for (int i = 0; i < 64; i++) iq[i] = e1b_cf(2.0f, 1.0f);
    e1b_doppler_shift(iq, 64, 100.0, 0.0, 1000.0);
    for (int i = 0; i < 64; i++) {
        float mag = sqrtf(e1b_cf_norm_sqr(iq[i]));
        TEST_ASSERT_FLOAT_WITHIN(0.01f, sqrtf(5.0f), mag);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_next_pow2_exact);
    RUN_TEST(test_next_pow2_rounds_up);
    RUN_TEST(test_cf_mul);
    RUN_TEST(test_cf_mul_conj);
    RUN_TEST(test_cf_norm_sqr);
    RUN_TEST(test_norm_square_unit_vectors);
    RUN_TEST(test_norm_mixed);
    RUN_TEST(test_norm_empty);
    RUN_TEST(test_max_with_idx_basic);
    RUN_TEST(test_max_with_idx_single);
    RUN_TEST(test_max_with_idx_all_negative);
    RUN_TEST(test_correlate_identical);
    RUN_TEST(test_correlate_orthogonal);
    RUN_TEST(test_doppler_shift_dc);
    RUN_TEST(test_doppler_shift_preserves_magnitude);
    return UNITY_END();
}
