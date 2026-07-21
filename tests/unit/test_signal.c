#include "unity.h"
#include "signal.h"
#include "constants.h"

void setUp(void) {}
void tearDown(void) {}

void test_signal_init_and_bipolar(void) {
    for (int prn = 1; prn <= 5; prn++) {
        e1b_signal_e1b_t sig;
        TEST_ASSERT_EQUAL_INT(0, e1b_signal_e1b_init(&sig, prn));
        
        int bipolar = 1;
        int sum = 0;
        for (int i = 0; i < sig.n_subchips; i++) {
            if (sig.code[i] != 1 && sig.code[i] != -1) {
                bipolar = 0;
            }
            sum += sig.code[i];
        }
        
        TEST_ASSERT_EQUAL_INT(1, bipolar);
        TEST_ASSERT_EQUAL_INT(E1B_E1_CODE_LEN, sig.n_subchips);
        TEST_ASSERT_EQUAL_INT(0, sum); // BOC(1,1) pairs cancel out
    }
}

void test_signal_autocorrelation(void) {
    e1b_signal_e1b_t s1;
    e1b_signal_e1b_init(&s1, 1);
    long peak = 0;
    for (int i = 0; i < s1.n_subchips; i++) {
        peak += (long)s1.code[i] * s1.code[i];
    }
    TEST_ASSERT_EQUAL_INT32(E1B_E1_CODE_LEN, peak);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_signal_init_and_bipolar);
    RUN_TEST(test_signal_autocorrelation);
    return UNITY_END();
}
