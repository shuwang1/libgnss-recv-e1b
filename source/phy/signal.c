#include "signal.h"
#include "constants.h"

#include <stddef.h>

/* libgnss-codes */
#include "galileo_codes.h"

int e1b_signal_e1b_init(e1b_signal_e1b_t *sig, int prn)
{
    if (!sig || prn < 1 || prn > 50)
        return -1;

    short primary[E1B_E1_PRIMARY_LEN];
    int len = 0;
    double crate = 0.0;
    /* Raw 4092-chip primary memory code (bipolar +/-1) from libgnss-codes.
     * Its sign convention (hex bit 0 -> -1) is a global flip vs the Rust
     * code table; immaterial to acquisition and absorbed by I/NAV polarity
     * resolution during decode. */
    if (!gencode_E1B(prn, &len, &crate, primary, E1B_E1_PRIMARY_LEN))
        return -1;
    if (len != E1B_E1_PRIMARY_LEN)
        return -1;

    /* BOC(1,1): each chip c -> (c, -c), matching gnss-rcv boc11. */
    for (int i = 0; i < E1B_E1_PRIMARY_LEN; i++) {
        int8_t c = (int8_t)primary[i];
        sig->code[2 * i]     = c;
        sig->code[2 * i + 1] = (int8_t)(-c);
    }

    sig->prn = prn;
    sig->carrier_hz = E1B_L1_HZ;
    sig->code_period_sec = E1B_E1_CODE_PERIOD;
    sig->subchip_rate = E1B_E1_SUBCHIP_RATE;
    sig->n_subchips = E1B_E1_CODE_LEN;
    return 0;
}
