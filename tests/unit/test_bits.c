#include "unity.h"
#include "bits.h"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void test_getbitu_nibble(void) {
    uint8_t buf[2] = { 0xB4, 0x2D };
    TEST_ASSERT_EQUAL_HEX32(0xB, e1b_getbitu(buf, 0, 4));
    TEST_ASSERT_EQUAL_HEX32(0x4, e1b_getbitu(buf, 4, 4));
}

void test_getbitu_byte(void) {
    uint8_t buf[2] = { 0xB4, 0x2D };
    TEST_ASSERT_EQUAL_HEX32(0xB4, e1b_getbitu(buf, 0, 8));
    TEST_ASSERT_EQUAL_HEX32(0x42, e1b_getbitu(buf, 4, 8)); // 0100 0010
}

void test_getbits_signed(void) {
    uint8_t buf[2] = { 0xB4, 0x2D };
    // 0xB = 1011 = -5
    TEST_ASSERT_EQUAL_INT32(-5, e1b_getbits(buf, 0, 4));
}

void test_getbitu2(void) {
    uint8_t buf[2] = { 0x12, 0x34 };
    // p1=0 l1=4 (val=1), p2=4 l2=4 (val=2) => 1<<4 | 2 = 0x12
    TEST_ASSERT_EQUAL_HEX32(0x12, e1b_getbitu2(buf, 0, 4, 4, 4));
    TEST_ASSERT_EQUAL_HEX32(0x13, e1b_getbitu2(buf, 0, 4, 8, 4)); // 1 and 3
}

void test_getbits2(void) {
    uint8_t buf[2] = { 0x82, 0x34 }; // 1000 0010 0011 0100
    // p1=0, l1=4 (val=8, bit 3 is 1 -> negative)
    // p2=8, l2=4 (val=3)
    // combined 8 bits: 1000 0011 = 0x83 = -125
    TEST_ASSERT_EQUAL_INT32(-125, e1b_getbits2(buf, 0, 4, 8, 4));
}

void test_setbitu(void) {
    uint8_t buf[4] = {0};
    e1b_setbitu(buf, 0, 4, 0xA);
    TEST_ASSERT_EQUAL_HEX8(0xA0, buf[0]);
    e1b_setbitu(buf, 4, 8, 0x55);
    // buf[0] was 1010 0000, now we put 0101 0101 at pos 4
    // pos 4-7: 0101 -> buf[0] = 1010 0101 = 0xA5
    // pos 8-11: 0101 -> buf[1] = 0101 0000 = 0x50
    TEST_ASSERT_EQUAL_HEX8(0xA5, buf[0]);
    TEST_ASSERT_EQUAL_HEX8(0x50, buf[1]);
}

void test_xor_bits(void) {
    TEST_ASSERT_EQUAL_UINT8(0, e1b_xor_bits(0xB4)); // 4 ones
    TEST_ASSERT_EQUAL_UINT8(1, e1b_xor_bits(0x07)); // 3 ones
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_getbitu_nibble);
    RUN_TEST(test_getbitu_byte);
    RUN_TEST(test_getbits_signed);
    RUN_TEST(test_getbitu2);
    RUN_TEST(test_getbits2);
    RUN_TEST(test_setbitu);
    RUN_TEST(test_xor_bits);
    return UNITY_END();
}
