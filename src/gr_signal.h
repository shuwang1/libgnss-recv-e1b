/*
 * gr_signal.h — Galileo E1-B signal parameters and spreading replica.
 *
 * Ported from gnss-rcv/src/code.rs (the E1-B branch). The 4092-chip primary
 * "memory" code comes from libgnss-codes (gencode_E1B); we apply BOC(1,1) here
 * to match the Rust boc11: each chip c -> (c, -c), doubling to 8184 sub-chips.
 */
#ifndef GR_SIGNAL_H
#define GR_SIGNAL_H

#include <stdint.h>

#define GR_E1_PRIMARY_LEN 4092              /* primary memory-code chips (4 ms) */
#define GR_E1_CODE_LEN    (2 * GR_E1_PRIMARY_LEN) /* BOC(1,1) sub-chips: 8184   */
#define GR_E1_CHIP_RATE   1.023e6           /* primary chip rate (chips/s)      */
#define GR_E1_SUBCHIP_RATE (2.0 * GR_E1_CHIP_RATE) /* BOC sub-chip rate         */
#define GR_E1_CODE_PERIOD 4e-3              /* primary code period (s)          */

typedef struct {
    int prn;                        /* 1..=50                                  */
    double carrier_hz;              /* GR_L1_HZ                                 */
    double code_period_sec;         /* GR_E1_CODE_PERIOD                        */
    double subchip_rate;            /* GR_E1_SUBCHIP_RATE                       */
    int n_subchips;                 /* GR_E1_CODE_LEN                           */
    int8_t code[GR_E1_CODE_LEN];    /* bipolar (+1/-1) BOC(1,1) replica         */
} gr_signal_e1b_t;

/* Initialize `sig` for `prn`. Returns 0 on success, -1 for an out-of-range or
 * unavailable PRN. */
int gr_signal_e1b_init(gr_signal_e1b_t *sig, int prn);

#endif /* GR_SIGNAL_H */
