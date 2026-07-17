/*
 * gr_inav.h — Galileo E1-B I/NAV decoder.
 *
 * Ported from gnss-rcv/src/{galileo_inav.rs,navigation.rs,fec.rs}. One symbol
 * per 4 ms code period (sign of prompt-I) is fed in; page-part sync (resolving
 * the Costas 180 deg and half-symbol-rate (-1)^n ambiguities) + de-interleave
 * (30x8) + K=7 r=1/2 Viterbi + CRC-24Q over 196 bits yield I/NAV words that fill
 * the ephemeris. Word type 5 carries the GST week + TOW and pins the transmit
 * anchor.
 *
 * The 196-bit I/NAV CRC-24Q is bit-serial (not byte-aligned), so libgnss-coding's
 * byte-oriented calc_crc24q does not apply here — the bit-serial CRC-24Q (same
 * 0x1864CFB poly) is implemented in gr_inav.c to match the reference exactly.
 */
#ifndef GR_INAV_H
#define GR_INAV_H

#include <stdbool.h>
#include <stdint.h>
#include "gr_ephemeris.h"

#define GR_INAV_PREAMBLE_LEN 10
#define GR_INAV_PAGE_PART_SYMBOLS 250   /* preamble(10) + 240 FEC symbols       */

typedef struct {
    uint8_t word_type;
    uint8_t bits[128];   /* 128 data bits, one bit per byte, MSB-first        */
} gr_inav_word_t;

typedef struct {
    uint8_t buf[600];        /* symbol search buffer (0/1)                    */
    int nbuf;
    uint64_t n_seen;         /* total symbols ever pushed (for (-1)^n parity) */
    uint8_t pending[114];    /* held even page-part frame                     */
    bool have_pending;

    gr_ephemeris_t eph;

    /* Transmit-time anchor (set on a word-5 page). */
    bool has_anchor;
    double anchor_tow_sec;   /* GST seconds-of-week + decode latency          */
    uint32_t anchor_week;
    double anchor_trk_phase; /* trk_phase (s) at the anchored TOW edge        */

    unsigned long words_ok;  /* CRC-valid words decoded                       */
    int prn;
} gr_inav_t;

/* Structural decode latency (s): word-5 TOW names the start of its own 2 s page,
 * emitted at page end. Mirrors INAV_DECODE_LATENCY_SEC in galileo_inav.rs. */
#define GR_INAV_DECODE_LATENCY_SEC (2.0 * GR_INAV_PAGE_PART_SYMBOLS * 4e-3)

void gr_inav_init(gr_inav_t *nav, int prn);
/* Reset the per-signal decode state on (re)acquisition; eph is preserved. */
void gr_inav_reset(gr_inav_t *nav);

/*
 * Feed one code-period prompt (its real/I component). Returns the decoded word
 * type (>0) if a CRC-valid word completed this call (eph updated, anchor pinned
 * on type 5), else 0. `ts_sec` is stream time; `trk_phase` = num_trk_periods *
 * code_sec.
 */
int gr_inav_feed(gr_inav_t *nav, double prompt_re, double ts_sec, double trk_phase);

/* --- exposed for unit tests (encode side + primitives) --- */
void gr_inav_viterbi_decode(const uint8_t *syms, int n_bits, uint8_t *out_bits);
void gr_inav_deinterleave(const uint8_t *in240, uint8_t *out240);
void gr_inav_interleave(const uint8_t *in240, uint8_t *out240);
uint32_t gr_inav_crc24q(const uint8_t *bits, int nbits);
void gr_inav_conv_encode(const uint8_t *bits, int nbits, uint8_t g2_inv, uint8_t *out);
void gr_inav_decode_ephemeris_word(gr_ephemeris_t *eph, const gr_inav_word_t *word);
void gr_inav_encode_word(const gr_ephemeris_t *eph, uint8_t word_type, gr_inav_word_t *out);
/* Render one CRC-valid page carrying `word` to its 500-symbol stream. */
void gr_inav_encode_page(const gr_inav_word_t *word, uint8_t *out500);

#endif /* GR_INAV_H */
