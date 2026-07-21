/* selftest — sanity checks for the receiver library foundation. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "signal.h"
#include "bits.h"

static int test_signal(void)
{
    int fails = 0;
    for (int prn = 1; prn <= 5; prn++) {
        e1b_signal_e1b_t sig;
        if (e1b_signal_e1b_init(&sig, prn) != 0) {
            printf("  PRN%02d: init FAILED\n", prn);
            fails++;
            continue;
        }
        /* bipolar + doubled length */
        int bipolar = 1, sum = 0;
        for (int i = 0; i < sig.n_subchips; i++) {
            if (sig.code[i] != 1 && sig.code[i] != -1)
                bipolar = 0;
            sum += sig.code[i];
        }
        /* BOC(1,1) sub-chips come in (c,-c) pairs -> exact zero DC sum */
        printf("  PRN%02d: len=%d bipolar=%d dc_sum=%d first8=[%d %d %d %d %d %d %d %d]\n",
               prn, sig.n_subchips, bipolar, sum,
               sig.code[0], sig.code[1], sig.code[2], sig.code[3],
               sig.code[4], sig.code[5], sig.code[6], sig.code[7]);
        if (!bipolar || sig.n_subchips != E1B_E1_CODE_LEN || sum != 0)
            fails++;
    }

    /* Zero-shift autocorrelation of PRN1 primary (undo BOC pairing) equals the
     * full sub-chip count; a large off-peak would indicate a bad code. */
    e1b_signal_e1b_t s1;
    e1b_signal_e1b_init(&s1, 1);
    long peak = 0;
    for (int i = 0; i < s1.n_subchips; i++)
        peak += (long)s1.code[i] * s1.code[i];
    printf("  PRN01 autocorr peak = %ld (expect %d)\n", peak, E1B_E1_CODE_LEN);
    if (peak != E1B_E1_CODE_LEN)
        fails++;
    return fails;
}

static int test_bits(void)
{
    int fails = 0;
    /* 0xB4 = 1011 0100 */
    uint8_t buf[2] = { 0xB4, 0x2D };
    if (e1b_getbitu(buf, 0, 4) != 0xB) { printf("  getbitu nibble FAIL\n"); fails++; }
    if (e1b_getbitu(buf, 0, 8) != 0xB4) { printf("  getbitu byte FAIL\n"); fails++; }
    /* top bit set over 4 bits -> 1011 = -5 signed */
    if (e1b_getbits(buf, 0, 4) != -5) { printf("  getbits FAIL got %d\n", e1b_getbits(buf,0,4)); fails++; }
    if (e1b_xor_bits(0xB4) != 0) { printf("  xor_bits FAIL\n"); fails++; } /* 4 ones */
    if (e1b_xor_bits(0x07) != 1) { printf("  xor_bits odd FAIL\n"); fails++; }
    printf("  bits: %s\n", fails ? "FAIL" : "ok");
    return fails;
}

int main(void)
{
    int fails = 0;
    printf("== selftest ==\n");
    printf("[signal]\n"); fails += test_signal();
    printf("[bits]\n");   fails += test_bits();
    printf("== %s (%d failures) ==\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
