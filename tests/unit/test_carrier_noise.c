/**
 * @file test_carrier_noise.c
 * @brief Q11 (BUG-UTIL-004 follow-up): sigma_c derivation + Hatch preset persistence.
 */
#include "unity.h"
#include "carrier_noise.h"
#include "hatch_filter.h"
#include <math.h>

#define LAM_E1 0.19029367279836734  /* c / 1575.42e6 */

void setUp(void) {}
void tearDown(void) {}

/* PLL thermal-noise model reference values (independent Python computation). */
static void test_nominal_45dbhz_10hz_1ms(void)
{
    double s = e1b_carrier_std_from_cn0(45.0, 10.0, 0.001, LAM_E1);
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, 0.0005428140, s);
}

static void test_e1b_locked_35dbhz_5hz_4ms(void)
{
    double s = e1b_carrier_std_from_cn0(35.0, 5.0, 0.004, LAM_E1);
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, 0.0012278567, s);
}

static void test_weak_30dbhz_10hz_1ms(void)
{
    double s = e1b_carrier_std_from_cn0(30.0, 10.0, 0.001, LAM_E1);
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, 0.0037092841, s);
}

static void test_monotonic_in_cn0(void)
{
    double s30 = e1b_carrier_std_from_cn0(30.0, 10.0, 0.001, LAM_E1);
    double s40 = e1b_carrier_std_from_cn0(40.0, 10.0, 0.001, LAM_E1);
    double s50 = e1b_carrier_std_from_cn0(50.0, 10.0, 0.001, LAM_E1);
    TEST_ASSERT_TRUE(s30 > s40);
    TEST_ASSERT_TRUE(s40 > s50);
}

static void test_floor_clamp(void)
{
    /* 45 dB-Hz, 5 Hz, 4 ms -> 0.38 mm raw, clamped to 0.5 mm floor. */
    double s = e1b_carrier_std_from_cn0(45.0, 5.0, 0.004, LAM_E1);
    TEST_ASSERT_EQUAL_DOUBLE(5e-4, s);
}

static void test_ceiling_clamp(void)
{
    /* 20 dB-Hz, 50 Hz, 1 ms -> 5.2 cm raw, clamped to 5 cm ceiling. */
    double s = e1b_carrier_std_from_cn0(20.0, 50.0, 0.001, LAM_E1);
    TEST_ASSERT_EQUAL_DOUBLE(5e-2, s);
}

static void test_invalid_inputs_return_zero(void)
{
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(19.9, 10.0, 0.001, LAM_E1));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(60.1, 10.0, 0.001, LAM_E1));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(NAN, 10.0, 0.001, LAM_E1));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(45.0, 0.0, 0.001, LAM_E1));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(45.0, 10.0, 0.0, LAM_E1));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(45.0, 10.0, 0.001, 0.0));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(45.0, -1.0, 0.001, LAM_E1));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, e1b_carrier_std_from_cn0(45.0, 10.0, -0.001, LAM_E1));
}

/* Wiring assumption: a per-satellite sigma_c preset via bank_get + filter
 * setter survives gnss_hatch_bank_reset (the solver resets banks on
 * anchor/geometry changes; the preset must not be lost). */
static void test_preset_survives_bank_reset(void)
{
    gnss_hatch_bank_t bank;
    gnss_hatch_bank_init(&bank, 25, 2.5);
    gnss_hatch_filter_t *hf = gnss_hatch_bank_get(&bank, 5, LAM_E1);
    TEST_ASSERT_NOT_NULL(hf);
    gnss_hatch_filter_set_carrier_std(hf, 0.002);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.002, hf->carrier_std_m);
    gnss_hatch_bank_reset(&bank);
    hf = gnss_hatch_bank_get(&bank, 5, LAM_E1);
    TEST_ASSERT_NOT_NULL(hf);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.002, hf->carrier_std_m);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nominal_45dbhz_10hz_1ms);
    RUN_TEST(test_e1b_locked_35dbhz_5hz_4ms);
    RUN_TEST(test_weak_30dbhz_10hz_1ms);
    RUN_TEST(test_monotonic_in_cn0);
    RUN_TEST(test_floor_clamp);
    RUN_TEST(test_ceiling_clamp);
    RUN_TEST(test_invalid_inputs_return_zero);
    RUN_TEST(test_preset_survives_bank_reset);
    return UNITY_END();
}