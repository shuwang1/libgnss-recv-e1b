/* inav.c — Galileo E1-B I/NAV decoder (port of galileo_inav.rs + fec.rs). */
#include <string.h>
#include <math.h>
#include "viterbi.h"

static inline uint8_t parity(uint32_t x) { return (uint8_t)(__builtin_popcount(x) & 1); }

/* --- Viterbi decode (galileo_inav.rs viterbi_decode) --- */
void e1b_inav_viterbi_decode(const uint8_t *syms, int n_bits, uint8_t *out_bits)
{
    enum { NSTATES = 64 };
    const uint32_t INF = 0x3fffffffu;
    int next[NSTATES][2];
    uint8_t exp1[NSTATES][2], exp2[NSTATES][2];
    for (int s = 0; s < NSTATES; s++)
        for (int b = 0; b < 2; b++) {
            uint32_t reg = ((uint32_t)b << 6) | (uint32_t)s;
            next[s][b] = (int)(reg >> 1);
            exp1[s][b] = parity(reg & G1);
            exp2[s][b] = parity(reg & G2) ^ G2_INVERTED;
        }

    uint32_t pm[NSTATES];
    for (int s = 0; s < NSTATES; s++) pm[s] = INF;
    pm[0] = 0;

    /* traceback: per step per state (input bit, predecessor). */
    static uint8_t tb_b[128][NSTATES];
    static uint8_t tb_p[128][NSTATES];
    for (int t = 0; t < n_bits; t++) {
        uint8_t r1 = syms[2 * t], r2 = syms[2 * t + 1];
        uint32_t npm[NSTATES];
        for (int s = 0; s < NSTATES; s++) npm[s] = INF;
        for (int s = 0; s < NSTATES; s++) {
            if (pm[s] >= INF) continue;
            for (int b = 0; b < 2; b++) {
                uint32_t metric = (uint32_t)(exp1[s][b] ^ r1) + (uint32_t)(exp2[s][b] ^ r2);
                int ns = next[s][b];
                uint32_t cand = pm[s] + metric;
                if (cand < npm[ns]) {
                    npm[ns] = cand;
                    tb_b[t][ns] = (uint8_t)b;
                    tb_p[t][ns] = (uint8_t)s;
                }
            }
        }
        memcpy(pm, npm, sizeof(pm));
    }
    int state = 0; /* terminated trellis ends at state 0 */
    for (int t = n_bits - 1; t >= 0; t--) {
        out_bits[t] = tb_b[t][state];
        state = tb_p[t][state];
    }
}

