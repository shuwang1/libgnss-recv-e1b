#include "unity.h"
#include "fft.h"
#include <math.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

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

/* ---- FFT round-trip ---- */

void test_fft_roundtrip_impulse(void) {
    const int N = 64;
    e1b_fft_t fft;
    TEST_ASSERT_EQUAL_INT(0, e1b_fft_init(&fft, N));

    e1b_cf_t *in  = e1b_fft_alloc(N);
    e1b_cf_t *out = e1b_fft_alloc(N);
    TEST_ASSERT_NOT_NULL(in);
    TEST_ASSERT_NOT_NULL(out);

    memset(in, 0, (size_t)N * sizeof(e1b_cf_t));
    in[0] = e1b_cf(1.0f, 0.0f);

    e1b_fft_forward(&fft, in, out);

    for (int i = 0; i < N; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f, out[i].re);
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.0f, out[i].im);
    }

    e1b_fft_inverse(&fft, out, in);
    for (int i = 0; i < N; i++) {
        float expected_re = (i == 0) ? (float)N : 0.0f;
        TEST_ASSERT_FLOAT_WITHIN(1e-3f, expected_re, in[i].re);
        TEST_ASSERT_FLOAT_WITHIN(1e-3f, 0.0f, in[i].im);
    }

    e1b_fft_dealloc(in);
    e1b_fft_dealloc(out);
    e1b_fft_free(&fft);
}

void test_fft_roundtrip_random(void) {
    const int N = 256;
    e1b_fft_t fft;
    TEST_ASSERT_EQUAL_INT(0, e1b_fft_init(&fft, N));

    e1b_cf_t *orig = e1b_fft_alloc(N);
    e1b_cf_t *freq = e1b_fft_alloc(N);
    e1b_cf_t *back = e1b_fft_alloc(N);

    unsigned seed = 42;
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245 + 12345;
        orig[i].re = (float)((seed >> 16) & 0x7FFF) / 16384.0f - 1.0f;
        seed = seed * 1103515245 + 12345;
        orig[i].im = (float)((seed >> 16) & 0x7FFF) / 16384.0f - 1.0f;
    }

    e1b_fft_forward(&fft, orig, freq);
    e1b_fft_inverse(&fft, freq, back);

    for (int i = 0; i < N; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1e-2f, orig[i].re, back[i].re / N);
        TEST_ASSERT_FLOAT_WITHIN(1e-2f, orig[i].im, back[i].im / N);
    }

    e1b_fft_dealloc(orig);
    e1b_fft_dealloc(freq);
    e1b_fft_dealloc(back);
    e1b_fft_free(&fft);
}

void test_fft_parseval(void) {
    const int N = 128;
    e1b_fft_t fft;
    e1b_fft_init(&fft, N);

    e1b_cf_t *time = e1b_fft_alloc(N);
    e1b_cf_t *freq = e1b_fft_alloc(N);

    for (int i = 0; i < N; i++)
        time[i] = e1b_cf(sinf(2.0f * 3.14159f * 5 * i / N), 0.0f);

    e1b_fft_forward(&fft, time, freq);

    double energy_time = e1b_norm_square(time, N);
    double energy_freq = e1b_norm_square(freq, N) / N;
    TEST_ASSERT_TRUE(fabs(energy_time - energy_freq) < 1e-3);

    e1b_fft_dealloc(time);
    e1b_fft_dealloc(freq);
    e1b_fft_free(&fft);
}

void test_fft_alloc_dealloc(void) {
    e1b_cf_t *p = e1b_fft_alloc(64);
    TEST_ASSERT_NOT_NULL(p);
    TEST_ASSERT_EQUAL_UINT(0, ((uintptr_t)p) % 16);
    e1b_fft_dealloc(p);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_next_pow2_exact);
    RUN_TEST(test_next_pow2_rounds_up);
    RUN_TEST(test_fft_roundtrip_impulse);
    RUN_TEST(test_fft_roundtrip_random);
    RUN_TEST(test_fft_parseval);
    RUN_TEST(test_fft_alloc_dealloc);
    return UNITY_END();
}
