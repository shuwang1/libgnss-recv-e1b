/*
 * inav.h — Galileo E1-B I/NAV decoder.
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
 * 0x1864CFB poly) is implemented in inav.c to match the reference exactly.
 */
#ifndef E1B_INAV_H
#define E1B_INAV_H

#include <stdbool.h>
#include <stdint.h>
#include "ephemeris.h"
#include "galileo_osnma.h"

#define E1B_INAV_PREAMBLE_LEN 10
#define E1B_INAV_PAGE_PART_SYMBOLS 250   /* preamble(10) + 240 FEC symbols       */
#define E1B_INAV_MAX_HITS 256            /* preamble-hit indices retained per channel */

typedef struct {
    uint8_t word_type;
    uint8_t bits[128];   /* 128 data bits, one bit per byte, MSB-first        */
    uint8_t osnma_bits[OSNMA_BITS_PER_PAGE]; /* 40-bit OSNMA field (page[132..171]) */
} e1b_inav_word_t;

typedef struct {
    uint8_t buf[600];        /* symbol search buffer (0/1)                    */
    float   soft[600];       /* soft symbol buffer (prompt real part, LLR)   */
    int nbuf;
    uint64_t n_seen;         /* total symbols ever pushed (for (-1)^n parity) */
    uint8_t pending[114];    /* held even page-part frame                     */
    bool have_pending;

    ephem_t eph;

    /* Atomic IODnav staging buffer (Galileo OS SIS ICD v2.1 §5.1.1):
     * Words 1..4 each carry a 10-bit IODnav (bits 7..16). Staging ensures
     * parameters from different ephemeris issues are never stitched together
     * across an in-flight ephemeris cutover. */
    ephem_t staging_eph;
    int32_t staging_iodnav;  /* active 10-bit IODnav for words 1..4 (-1=none) */
    uint8_t staging_mask;    /* bitmask of consistent words 1..5 in staging   */

    /* S3 provenance: true ONLY when eph was atomically committed from
     * same-session CRC-24Q-verified I/NAV words 1..4 (matching IODnav) + 5. */
    bool    eph_from_rf;
    double  eph_arrival_s;   /* stream time [s] complete IODnav issue arrived */
    int32_t committed_iodnav;/* 10-bit IODnav of committed RF eph (-1=none)   */

    /* Transmit-time anchor (set on a word-5 page). */
    bool has_anchor;
    double anchor_tow_sec;   /* GST seconds-of-week + decode latency          */
    uint32_t anchor_week;
    double anchor_trk_phase; /* trk_phase (s) at the anchored TOW edge        */
    uint8_t e1b_dvs;         /* Word-5 E1-B Data Validity Status (0 = valid)  */
    bool has_word5;          /* True once a CRC-valid Word 5 has been decoded */
    double word5_ts_sec;     /* Stream time of most recent CRC-valid Word 5   */

    unsigned long words_ok;  /* CRC-valid words decoded                       */

    /* Nav-health counters. Cumulative over the whole run and deliberately NOT
     * cleared by e1b_inav_reset(): a channel may re-lock many times (a weak SV
     * cycling the LOST threshold does), and the question is whether any page-part
     * ever framed, not whether the last lock did. They separate the three ways a
     * decode can end with words_ok == 0:
     *   symbols_fed >> preamble_hits   the 250-symbol window never aligns
     *   preamble_hits >> crc_attempts  page-parts fail to pair (odd orphaned)
     *   crc_attempts >> crc_ok         Viterbi output fails CRC-24Q
     * crc_ok must equal words_ok; a divergence means these counters are wrong.
     * symbols_fed is the co-located emitter: if it is also 0, the decoder was
     * never fed and a zero elsewhere proves nothing. */
    unsigned long symbols_fed;      /* symbols pushed (one per 4 ms prompt)   */
    unsigned long preamble_hits;    /* match_preamble() returned 1            */
    unsigned long parts_even;       /* page-part held as the even half        */
    unsigned long parts_odd_orphan; /* odd page-part arrived with none held   */
    unsigned long crc_attempts;     /* 228-bit pages formed and CRC-checked   */
    unsigned long crc_ok;           /* CRC matched                            */
    unsigned long crc_fail;         /* CRC mismatched                         */
    unsigned long crc_fail_after_ok;/* CRC failed after first CRC-valid word  */

    /* Symbol index (n_seen) at each preamble hit, in order. A 10-symbol match
     * has a ~4 x 2^-10 false-alarm rate per tested window position, so a hit
     * count alone cannot separate real framing from noise: real page-parts are
     * exactly E1B_INAV_PAGE_PART_SYMBOLS apart, false alarms are not. Bounded,
     * with truncation recorded -- a spacing statistic over a truncated array is
     * a lower bound, not a total. */
    uint32_t hit_idx[E1B_INAV_MAX_HITS];
    unsigned n_hits;
    bool hits_truncated;

    galileo_osnma_sv_t osnma; /* Galileo OSNMA 40-bit odd-page subframe reassembler (RM-06) */

    int prn;
} e1b_inav_t;

/* Structural decode latency (s): word-5 TOW names the start of its own 2 s page,
 * emitted at page end. Mirrors INAV_DECODE_LATENCY_SEC in galileo_inav.rs. */
#define E1B_INAV_DECODE_LATENCY_SEC (2.0 * E1B_INAV_PAGE_PART_SYMBOLS * 4e-3)

void e1b_inav_init(e1b_inav_t *nav, int prn);
/* Reset the per-signal decode state on (re)acquisition; eph is preserved. */
void e1b_inav_reset(e1b_inav_t *nav);
/* Invalidate only in-progress symbol/page-part buffers across a signal gap;
 * preserves committed ephemeris, anchor, and cumulative health counters. */
void e1b_inav_invalidate_partial(e1b_inav_t *nav);

/*
 * Feed one code-period prompt (its real/I component). Returns the decoded word
 * type (>0) if a CRC-valid word completed this call (eph updated, anchor pinned
 * on type 5), else 0. `ts_sec` is stream time; `trk_phase` = num_trk_periods *
 * code_sec.
 */
int e1b_inav_feed(e1b_inav_t *nav, double prompt_re, double ts_sec, double trk_phase);

/* --- exposed for unit tests (encode side + primitives) ---
 * Viterbi decoding is libgnss-coding's inav_viterbi_hamming_decode() ("viterbi.h"). */
void e1b_inav_deinterleave(const uint8_t *in240, uint8_t *out240);
void e1b_inav_interleave(const uint8_t *in240, uint8_t *out240);
uint32_t crc24_calcq_bits(const uint8_t *bits, size_t nbits);
void e1b_inav_conv_encode(const uint8_t *bits, int nbits, uint8_t g2_inv, uint8_t *out);
void e1b_inav_decode_ephemeris_word(ephem_t *eph, const e1b_inav_word_t *word);
void e1b_inav_encode_word(const ephem_t *eph, uint8_t word_type, e1b_inav_word_t *out);
/* Render one CRC-valid page carrying `word` to its 500-symbol stream. */
void e1b_inav_encode_page(const e1b_inav_word_t *word, uint8_t *out500);

#endif /* E1B_INAV_H */
