#include "unity.h"
#include "channel.h"
#include "constants.h"
#include <string.h>
#include <math.h>

void setUp(void) {}
void tearDown(void) {}

/* ---- lifecycle ---- */

void test_channel_init_valid(void) {
    E1B_Channel_t ch;
    TEST_ASSERT_EQUAL_INT(0, e1b_channel_init(&ch, 12, 4.092e6, 0.0, false, false, 0));
    TEST_ASSERT_EQUAL_INT(12, ch.prn);
    TEST_ASSERT_TRUE(ch.fs == 4.092e6);
    TEST_ASSERT_TRUE(ch.fi == 0.0);
    TEST_ASSERT_FALSE(ch.invert_spectrum);
    TEST_ASSERT_FALSE(ch.verbose);
    e1b_channel_free(&ch);
}

void test_channel_init_invalid_prn(void) {
    E1B_Channel_t ch;
    TEST_ASSERT_EQUAL_INT(-1, e1b_channel_init(&ch, 0, 4.092e6, 0.0, false, false, 0));
    TEST_ASSERT_EQUAL_INT(-1, e1b_channel_init(&ch, 51, 4.092e6, 0.0, false, false, 0));
}

void test_channel_code_sp_rounding(void) {
    /* fs = 4.092e6 is 4091999.999... in double; code_sp must be 16368, not 16367 */
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 1, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_EQUAL_INT(16368, ch.code_sp);
    e1b_channel_free(&ch);
}

void test_channel_code_sp_2484(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 1, 2.484e6, 0.0, false, false, 0);
    TEST_ASSERT_EQUAL_INT(9936, ch.code_sp);
    e1b_channel_free(&ch);
}

/* ---- initial state ---- */

void test_channel_initial_state_idle(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 5, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_EQUAL_INT(E1B_ST_IDLE, ch.state);
    TEST_ASSERT_FALSE(e1b_channel_is_tracking(&ch));
    TEST_ASSERT_FALSE(e1b_channel_is_acquiring(&ch));
    e1b_channel_free(&ch);
}

void test_channel_initial_wants_acq(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 5, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_TRUE(e1b_channel_wants_acq(&ch));
    e1b_channel_free(&ch);
}

void test_channel_ephemeris_incomplete(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 5, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_FALSE(e1b_channel_ephemeris_complete(&ch));
    e1b_channel_free(&ch);
}

/* ---- state transitions ---- */

void test_channel_admit_acquisition(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 5, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_TRUE(e1b_channel_wants_acq(&ch));

    e1b_channel_admit_acquisition(&ch);
    TEST_ASSERT_TRUE(e1b_channel_is_acquiring(&ch));
    TEST_ASSERT_FALSE(e1b_channel_wants_acq(&ch));
    TEST_ASSERT_EQUAL_INT(E1B_ST_ACQ, ch.state);

    e1b_channel_free(&ch);
}

void test_channel_wants_acq_only_when_idle(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 5, 4.092e6, 0.0, false, false, 0);
    e1b_channel_admit_acquisition(&ch);
    /* now in ACQ state — wants_acq should be false even if set */
    ch.wants_acq = true;
    TEST_ASSERT_FALSE(e1b_channel_wants_acq(&ch));
    e1b_channel_free(&ch);
}

/* ---- idle backoff ---- */

void test_channel_idle_backoff(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 5, 4.092e6, 0.0, false, false, 0);
    e1b_channel_admit_acquisition(&ch);

    /* process enough ACQ periods for T_ACQ (0.01 s) to elapse:
     * 0.01 / 0.004 = 2.5 → need 3 periods with a zero window (no signal → fail) */
    int two_sp = 2 * ch.code_sp;
    Complex_f_t *window = (Complex_f_t *)calloc((size_t)two_sp, sizeof(Complex_f_t));
    for (int i = 0; i < 4; i++)
        e1b_channel_process(&ch, window, (double)(i + 1) * E1B_E1_CODE_PERIOD);

    /* should be back in IDLE after failed acquisition */
    TEST_ASSERT_EQUAL_INT(E1B_ST_IDLE, ch.state);
    TEST_ASSERT_FALSE(e1b_channel_wants_acq(&ch));

    /* run enough idle periods to exceed the backoff timer (T_IDLE = 3.0 s) */
    int idle_periods = (int)(3.0 / E1B_E1_CODE_PERIOD) + 2;
    for (int i = 0; i < idle_periods; i++)
        e1b_channel_process(&ch, window, (double)(i + 6) * E1B_E1_CODE_PERIOD);

    TEST_ASSERT_TRUE(e1b_channel_wants_acq(&ch));

    free(window);
    e1b_channel_free(&ch);
}

/* ---- signal parameters ---- */

void test_channel_signal_params(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 9, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_TRUE(ch.fc == E1B_L1_HZ);
    TEST_ASSERT_TRUE(ch.code_sec == E1B_E1_CODE_PERIOD);
    TEST_ASSERT_EQUAL_INT(E1B_E1_CODE_LEN, ch.code_len);
    TEST_ASSERT_EQUAL_INT(9, ch.sig.prn);
    TEST_ASSERT_EQUAL_INT(E1B_E1_CODE_LEN, ch.sig.n_subchips);
    e1b_channel_free(&ch);
}

void test_channel_nav_init(void) {
    E1B_Channel_t ch;
    e1b_channel_init(&ch, 24, 4.092e6, 0.0, false, false, 0);
    TEST_ASSERT_EQUAL_INT(24, ch.nav.prn);
    TEST_ASSERT_EQUAL_UINT(0, ch.nav.words_ok);
    TEST_ASSERT_FALSE(ch.nav.has_anchor);
    e1b_channel_free(&ch);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_channel_init_valid);
    RUN_TEST(test_channel_init_invalid_prn);
    RUN_TEST(test_channel_code_sp_rounding);
    RUN_TEST(test_channel_code_sp_2484);
    RUN_TEST(test_channel_initial_state_idle);
    RUN_TEST(test_channel_initial_wants_acq);
    RUN_TEST(test_channel_ephemeris_incomplete);
    RUN_TEST(test_channel_admit_acquisition);
    RUN_TEST(test_channel_wants_acq_only_when_idle);
    RUN_TEST(test_channel_idle_backoff);
    RUN_TEST(test_channel_signal_params);
    RUN_TEST(test_channel_nav_init);
    return UNITY_END();
}
