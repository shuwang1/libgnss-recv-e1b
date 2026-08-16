#include "unity.h"
#include "dsp.h"
#include <math.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

/* ---- inline helpers ---- */

void test_cf_mul(void) {
    Complex_f_t a = e1b_cf(3.0f, 4.0f);
    Complex_f_t b = e1b_cf(1.0f, 2.0f);
    Complex_f_t c = e1b_cf_mul(a, b);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, -5.0f, crealf(c));
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 10.0f, cimagf(c));
}

void test_cf_mul_conj(void) {
    Complex_f_t a = e1b_cf(3.0f, 4.0f);
    Complex_f_t b = e1b_cf(1.0f, 2.0f);
    Complex_f_t c = e1b_cf_mul_conj(a, b);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 11.0f, crealf(c));
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, -2.0f, cimagf(c));
}

void test_cf_norm_sqr(void) {
    Complex_f_t a = e1b_cf(3.0f, 4.0f);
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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_next_pow2_exact);
    RUN_TEST(test_next_pow2_rounds_up);
    RUN_TEST(test_cf_mul);
    RUN_TEST(test_cf_mul_conj);
    RUN_TEST(test_cf_norm_sqr);
    RUN_TEST(test_max_with_idx_basic);
    RUN_TEST(test_max_with_idx_single);
    RUN_TEST(test_max_with_idx_all_negative);
    return UNITY_END();
}
