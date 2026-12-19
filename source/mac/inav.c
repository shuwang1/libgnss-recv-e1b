/* inav.c — Galileo E1-B I/NAV decoder (port of galileo_inav.rs + fec.rs). */
#include "inav.h"
#include "osnma.h"
#include "constants.h"
#include "viterbi.h"   /* libgnss-coding: inav_viterbi_hamming_decode */

#include <stdio.h>    /* E1B_NAV_DUMP diagnostic */
#include <stdlib.h>   /* getenv */
#include <string.h>
#include <math.h>

/* Shared K=7 r=1/2 convolutional code (G1=171o, G2=133o, G2 inverted). */
#define G1 0171u
#define G2 0133u
#define G2_INVERTED 1u

static const uint8_t PREAMBLE[E1B_INAV_PREAMBLE_LEN] = {0,1,0,1,1,0,0,0,0,0};

static inline uint8_t parity(uint32_t x) { return (uint8_t)(__builtin_popcount(x) & 1); }

/* CRC-24Q: provided by libgnss-coding (crc24.c), declared in inav.h. */

/* --- rate-1/2 convolutional encode (fec.rs conv_encode) --- */
void e1b_inav_conv_encode(const uint8_t *bits, int nbits, uint8_t g2_inv, uint8_t *out)
{
    uint32_t state = 0;
    for (int i = 0; i < nbits; i++) {
        uint32_t reg = ((bits[i] & 1u) << 6) | state;
        out[2 * i]     = parity(reg & G1);
        out[2 * i + 1] = parity(reg & G2) ^ g2_inv;
        state = reg >> 1;
    }
}

/* Viterbi decode lives in libgnss-coding: inav_viterbi_hamming_decode(). */

/* --- block interleaver 30 cols x 8 rows (galileo_inav.rs) --- */
void e1b_inav_interleave(const uint8_t *in240, uint8_t *out240)
{
    for (int i = 0; i < 240; i++)
        out240[(i % 8) * 30 + i / 8] = in240[i];
}
void e1b_inav_deinterleave(const uint8_t *in240, uint8_t *out240)
{
    for (int j = 0; j < 240; j++)
        out240[(j % 30) * 8 + j / 30] = in240[j];
}

static uint32_t bits_to_u32(const uint8_t *bits, int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | (bits[i] & 1u);
    return v;
}

/* reverse8 is retained below for use by e1b_inav_encode_word. */
static uint8_t reverse8(uint8_t v)
{
    v = (uint8_t)((v >> 4) | (v << 4));
    v = (uint8_t)(((v & 0xCC) >> 2) | ((v & 0x33) << 2));
    v = (uint8_t)(((v & 0xAA) >> 1) | ((v & 0x55) << 1));
    return v;
}

/* --- bit-packing helper: 1-bit-per-byte → packed 8-per-byte (MSB first) ---
 * Converts the receiver's e1b_inav_word_t.bits[128] format (one uint8_t per
 * bit, value 0 or 1) into the 16-byte packed format expected by
 * galileo_inav_sbf2eph() (MSB of byte[0] = ICD bit 1). */
static void pack_bits(const uint8_t *bits128, uint8_t out16[16])
{
    memset(out16, 0, 16);
    for (int i = 0; i < 128; i++)
        out16[i / 8] |= (uint8_t)((bits128[i] & 1u) << (7 - (i % 8)));
}

void e1b_inav_decode_ephemeris_word(ephem_t *e, const e1b_inav_word_t *word)
{
    /* Convert 1-bit-per-byte → packed 8-per-byte for the library decoder. */
    uint8_t nav[16];
    pack_bits(word->bits, nav);

    /* Delegate orbit/clock/BGD/health/week parsing to the library function.
     * Ionosphere (word 5) and GGTO (word 10) land in a local Ionoutc_t;
     * TOW (word 5) comes back via tow_out. */
    Ionoutc_t ion;
    memset(&ion, 0, sizeof(ion));
    double tow = 0.0;
    galileo_inav_sbf2eph(nav, (int)word->word_type, e, &ion, &tow);

    /* Track which word types have been received (words 1–5 carry orbit/clock). */
    if (word->word_type >= 1 && word->word_type <= 5)
        e->eph_mask |= (uint8_t)(1u << word->word_type);

    /* Propagate word-5 ionosphere / health fields into receiver-side ephem_t. */
    if (word->word_type == 5) {
        e->ai0            = ion.ai[0];
        e->ai1            = ion.ai[1];
        e->ai2            = ion.ai[2];
        e->iono_storm     = (uint8_t)ion.ai[3]; /* disturbance region flags */
        e->gal_iono_valid = true;
        e->tow            = (uint32_t)tow;
    }

    /* Propagate word-10 GGTO fields into receiver-side ephem_t. */
    if (word->word_type == 10) {
        e->a0g        = ion.a0g;
        e->a1g        = ion.a1g;
        e->t0g        = ion.t0g;
        e->wn0g       = ion.wn0g;
        e->ggto_valid = true;
    }
}

/* --- encoder (inverse; for tests / synth) --- */
static void set_word_bits(uint8_t *bits, int start, int len, int64_t val)
{
    uint64_t u = (uint64_t)val;
    for (int i = 0; i < len; i++)
        bits[start - 1 + i] = (uint8_t)((u >> (len - 1 - i)) & 1u);
}

void e1b_inav_encode_word(const ephem_t *e, uint8_t wt, e1b_inav_word_t *out)
{
    memset(out->bits, 0, sizeof(out->bits));
    out->word_type = wt;
    #define R(x) ((int64_t)llround(x))
    set_word_bits(out->bits, 1, 6, wt);
    switch (wt) {
    case 1:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 17, 14, (uint32_t)(e->toe.sec) / 60);
        set_word_bits(out->bits, 31, 32, R(e->M0 / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 63, 32, R(e->ecc / E1B_P2_33));
        set_word_bits(out->bits, 95, 32, R(e->sqrtA / E1B_P2_19));
        break;
    case 2:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 17, 32, R(e->OMG0 / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 49, 32, R(e->inc0 / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 81, 32, R(e->aop / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 113, 14, R(e->idot / (E1B_P2_43 * E1B_SC2RAD)));
        break;
    case 3:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 17, 24, R(e->OMGd / (E1B_P2_43 * E1B_SC2RAD)));
        set_word_bits(out->bits, 41, 16, R(e->deltan / (E1B_P2_43 * E1B_SC2RAD)));
        set_word_bits(out->bits, 57, 16, R(e->cuc / E1B_P2_29));
        set_word_bits(out->bits, 73, 16, R(e->cus / E1B_P2_29));
        set_word_bits(out->bits, 89, 16, R(e->crc / E1B_P2_5));
        set_word_bits(out->bits, 105, 16, R(e->crs / E1B_P2_5));
        break;
    case 4:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 23, 16, R(e->cic / E1B_P2_29));
        set_word_bits(out->bits, 39, 16, R(e->cis / E1B_P2_29));
        set_word_bits(out->bits, 55, 14, (uint32_t)(e->toc.sec) / 60);
        set_word_bits(out->bits, 69, 31, R(e->af[0] / E1B_P2_34));
        set_word_bits(out->bits, 100, 21, R(e->af[1] / E1B_P2_46));
        set_word_bits(out->bits, 121, 6, R(e->af[2] / E1B_P2_59));
        break;
    case 5:
        set_word_bits(out->bits, 7, 11, R(e->ai0 / E1B_P2_2));
        set_word_bits(out->bits, 18, 11, R(e->ai1 / E1B_P2_8));
        set_word_bits(out->bits, 29, 14, R(e->ai2 / E1B_P2_15));
        set_word_bits(out->bits, 43, 5, (int64_t)(reverse8((uint8_t)(e->iono_storm << 3))));
        set_word_bits(out->bits, 48, 10, R(e->tgd[0] / E1B_P2_32));
        /* F09: BGD(E1,E5b) — ICD word-5 bits 58-67, matching the shared
         * decoder layout (inav2ephemeris.c: eph->tgd[1] = S(58,10)*2^-32). */
        set_word_bits(out->bits, 58, 10, R(e->tgd[1] / E1B_P2_32));
        set_word_bits(out->bits, 74, 12, e->toe.week);
        set_word_bits(out->bits, 86, 20, e->tow);
        break;
    case 10:
        set_word_bits(out->bits, 87, 16, R(e->a0g / E1B_P2_35));
        set_word_bits(out->bits, 103, 12, R(e->a1g / E1B_P2_51));
        set_word_bits(out->bits, 115, 8, e->t0g / 3600);
        set_word_bits(out->bits, 123, 6, e->wn0g);
        break;
    default: break;
    }
    #undef R
}

void e1b_inav_encode_page(const e1b_inav_word_t *word, uint8_t *out500)
{
    uint8_t page[228];
    memset(page, 0, sizeof(page));
    memcpy(&page[2], &word->bits[0], 112);      /* Data k -> even part      */
    page[114] = 1;                              /* odd page-part flag       */
    memcpy(&page[116], &word->bits[112], 16);   /* Data j -> odd part       */
    /* page[132..172] OSNMA left zero (out of scope) */
    uint32_t crc = crc24_calcq_bits(page, 196);
    for (int i = 0; i < 24; i++)
        page[196 + i] = (uint8_t)((crc >> (23 - i)) & 1u);

    /* render each 114-bit frame to a 250-symbol part */
    for (int part = 0; part < 2; part++) {
        const uint8_t *frame = &page[part * 114];
        uint8_t framed[120];
        memcpy(framed, frame, 114);
        memset(&framed[114], 0, 6);             /* convolutional tail       */
        uint8_t coded[240], inter[240];
        e1b_inav_conv_encode(framed, 120, G2_INVERTED, coded);
        e1b_inav_interleave(coded, inter);
        uint8_t *dst = out500 + part * E1B_INAV_PAGE_PART_SYMBOLS;
        memcpy(dst, PREAMBLE, E1B_INAV_PREAMBLE_LEN);
        memcpy(dst + E1B_INAV_PREAMBLE_LEN, inter, 240);
    }
}

/* --- streaming decoder --- */
void e1b_inav_init(e1b_inav_t *nav, int prn)
{
    memset(nav, 0, sizeof(*nav));
    nav->prn = prn;
    e1b_ephemeris_init(&nav->eph, prn);
    e1b_ephemeris_init(&nav->staging_eph, prn);
    nav->staging_iodnav = -1;
    nav->staging_mask = 0;
    nav->eph_from_rf = false;
    nav->eph_arrival_s = NAN;
    nav->committed_iodnav = -1;
    galileo_osnma_sv_init(&nav->osnma, prn);
}

void e1b_inav_reset(e1b_inav_t *nav)
{
    nav->nbuf = 0;
    nav->n_seen = 0;
    nav->have_pending = false;
    nav->has_anchor = false;
}

void e1b_inav_invalidate_partial(e1b_inav_t *nav)
{
    if (!nav) return;
    nav->nbuf = 0;
    nav->have_pending = false;
}

/* Match the 10-symbol front under every carrier-recovery ambiguity. Returns 1
 * and sets pol,alt on a match, else 0. Tries alt=0 (upright) first. */
static int match_preamble(const uint8_t *syms, uint8_t parity0, uint8_t *pol_o, uint8_t *alt_o)
{
    for (uint8_t alt = 0; alt <= 1; alt++)
        for (uint8_t pol = 0; pol <= 1; pol++) {
            int ok = 1;
            for (int j = 0; j < E1B_INAV_PREAMBLE_LEN; j++) {
                uint8_t v = syms[j] ^ pol ^ (alt & ((parity0 + (uint8_t)j) & 1));
                if (v != PREAMBLE[j]) { ok = 0; break; }
            }
            if (ok) { *pol_o = pol; *alt_o = alt; return 1; }
        }
    return 0;
}

/* Strip preamble, undo ambiguity, de-interleave + soft Viterbi -> 114-bit frame.
 * The soft buffer carries the raw prompt real parts.  Sign convention: the hard
 * buffer stores (prompt >= 0) ? 1 : 0, so positive prompt → sym=1 → bit 1.
 * For the soft Viterbi LLR (positive = bit 0 likely), the LLR must be negated:
 * LLR = -prompt_re.  Ambiguity correction is a sign flip (XOR in hard domain
 * becomes negation in LLR domain). */
static void decode_page_part(const uint8_t *part, const float *soft_part,
                             uint8_t pol, uint8_t alt,
                             uint8_t parity0, uint8_t *frame114)
{
    (void)part;
    inav_decode_page_part_soft(soft_part, pol, alt, parity0, frame114);
}

/* Assemble even+odd -> 228-bit page, CRC check, extract word. Returns 1 on a
 * CRC-valid word. */
static int assemble(e1b_inav_t *nav, const uint8_t *frame114, e1b_inav_word_t *out)
{
    if (frame114[0] == 0) {                 /* even page part: hold it */
        memcpy(nav->pending, frame114, 114);
        nav->have_pending = true;
        nav->parts_even++;
        return 0;
    }
    if (!nav->have_pending) {                /* odd without even */
        nav->parts_odd_orphan++;
        return 0;
    }
    uint8_t page[228];
    memcpy(&page[0], nav->pending, 114);
    memcpy(&page[114], frame114, 114);
    nav->have_pending = false;
    nav->crc_attempts++;
    if (crc24_calcq_bits(page, 196) != bits_to_u32(&page[196], 24)) {
        nav->crc_fail++;
        if (nav->crc_ok > 0)
            nav->crc_fail_after_ok++;
        return 0;
    }
    nav->crc_ok++;
    memcpy(&out->bits[0], &page[2], 112);              /* Data k */
    memcpy(&out->bits[112], &page[116], 16);           /* Data j */
    memcpy(out->osnma_bits, &page[132], OSNMA_BITS_PER_PAGE); /* 40-bit OSNMA */
    out->word_type = (uint8_t)bits_to_u32(&out->bits[0], 6);
    return 1;
}

/* push one symbol; returns 1 (and fills *out) on a CRC-valid word */
static int push_symbol(e1b_inav_t *nav, uint8_t sym, float soft_val,
                       e1b_inav_word_t *out)
{
    if (nav->nbuf >= (int)sizeof(nav->buf)) {
        /* safety: should not happen (buf drains at each part) */
        memmove(nav->buf, nav->buf + 1, (size_t)(nav->nbuf - 1));
        memmove(nav->soft, nav->soft + 1, (size_t)(nav->nbuf - 1) * sizeof(float));
        nav->nbuf--;
    }
    nav->buf[nav->nbuf] = sym & 1;
    nav->soft[nav->nbuf] = soft_val;
    nav->nbuf++;
    nav->n_seen++;
    nav->symbols_fed++;
    if (nav->nbuf < E1B_INAV_PAGE_PART_SYMBOLS)
        return 0;

    uint8_t parity0 = (uint8_t)((nav->n_seen - (uint64_t)nav->nbuf) & 1);
    uint8_t pol, alt;
    if (!match_preamble(nav->buf, parity0, &pol, &alt)) {
        memmove(nav->buf, nav->buf + 1, (size_t)(nav->nbuf - 1));
        memmove(nav->soft, nav->soft + 1, (size_t)(nav->nbuf - 1) * sizeof(float));
        nav->nbuf--;
        return 0;
    }
    nav->preamble_hits++;   /* a 250-symbol page-part candidate was found */
    if (nav->n_hits < E1B_INAV_MAX_HITS)
        nav->hit_idx[nav->n_hits++] = (uint32_t)nav->n_seen;
    else
        nav->hits_truncated = true;  /* spacing stats over this are a lower bound */
    uint8_t frame114[114];
    decode_page_part(nav->buf, nav->soft, pol, alt, parity0, frame114);

    /* Opt-in diagnostic (payload-vs-ambiguity investigation), enabled with
     * E1B_NAV_DUMP and bounded so it cannot flood. Its job is to separate "the
     * 240 payload symbols are wrong" from "the payload was decoded under the
     * wrong (pol,alt) ambiguity" -- the health counters cannot tell those apart
     * from outside the decoder. Read-only: it prints state the decoder already
     * computed and assigns no decoder variable. Inert unless the variable is
     * set, and inertness is checked against a zero-instrumentation build. */
    {
        static int nav_dump_budget = -1;
        if (nav_dump_budget < 0)
            nav_dump_budget = getenv("E1B_NAV_DUMP") ? 600 : 0;
        if (nav_dump_budget > 0) {
            nav_dump_budget--;
            fprintf(stderr, "[NAVDUMP] prn=%d hit=%u idx=%lu pol=%u alt=%u par0=%u frame=",
                    nav->prn, nav->n_hits, (unsigned long)nav->n_seen,
                    (unsigned)pol, (unsigned)alt, (unsigned)parity0);
            for (int b = 0; b < 114; b++)
                fputc('0' + (frame114[b] & 1), stderr);
            fputc('\n', stderr);
        }
    }

    /* drain the consumed 250-symbol part */
    int rem = nav->nbuf - E1B_INAV_PAGE_PART_SYMBOLS;
    memmove(nav->buf, nav->buf + E1B_INAV_PAGE_PART_SYMBOLS, (size_t)rem);
    memmove(nav->soft, nav->soft + E1B_INAV_PAGE_PART_SYMBOLS, (size_t)rem * sizeof(float));
    nav->nbuf = rem;
    return assemble(nav, frame114, out);
}

int e1b_inav_feed(e1b_inav_t *nav, double prompt_re, double ts_sec, double trk_phase)
{
    uint8_t sym = (prompt_re >= 0.0) ? 1 : 0;
    e1b_inav_word_t word;
    if (!push_symbol(nav, sym, (float)prompt_re, &word))
        return 0;

    nav->words_ok++;
    if (nav->staging_eph.ts_sec == 0.0)
        nav->staging_eph.ts_sec = ts_sec;

    /* Galileo OS SIS ICD v2.1 §5.1.1: Words 1..4 all carry a 10-bit IODnav
     * at ICD bits 7..16 (word.bits[6..15]). Never mix orbit/clock words from
     * different IODnav issues; accumulate into staging_eph and commit
     * atomically once Words 1..4 share the same IODnav and Word 5 is present. */
    if (word.word_type >= 1 && word.word_type <= 4) {
        int32_t iod = (int32_t)bits_to_u32(&word.bits[6], 10);
        if (nav->staging_iodnav != iod) {
            nav->staging_iodnav = iod;
            nav->staging_mask &= (uint8_t)~0x1Eu; /* clear words 1..4; preserve word 5 */
        }
        e1b_inav_decode_ephemeris_word(&nav->staging_eph, &word);
        nav->staging_mask |= (uint8_t)(1u << word.word_type);
    } else if (word.word_type == 5) {
        e1b_inav_decode_ephemeris_word(&nav->staging_eph, &word);
        nav->staging_mask |= (uint8_t)(1u << 5);
        /* ICD Table 44 bit 73 (0-based index 72): E1-B Data Validity Status (0=valid) */
        nav->e1b_dvs      = (uint8_t)(word.bits[72] & 1u);
        nav->has_word5    = true;
        nav->word5_ts_sec = ts_sec;
        /* Keep committed eph's word-5 fields (TOW, week, BGD, health, iono) fresh */
        nav->eph.ai0            = nav->staging_eph.ai0;
        nav->eph.ai1            = nav->staging_eph.ai1;
        nav->eph.ai2            = nav->staging_eph.ai2;
        nav->eph.iono_storm     = nav->staging_eph.iono_storm;
        nav->eph.gal_iono_valid = nav->staging_eph.gal_iono_valid;
        nav->eph.tgd[0]         = nav->staging_eph.tgd[0];
        nav->eph.tgd[1]         = nav->staging_eph.tgd[1];
        nav->eph.svhlth         = nav->staging_eph.svhlth;
        nav->eph.toe.week       = nav->staging_eph.toe.week;
        nav->eph.toc.week       = nav->staging_eph.toc.week;
        nav->eph.tow            = nav->staging_eph.tow;
    } else {
        e1b_inav_decode_ephemeris_word(&nav->staging_eph, &word);
        if (word.word_type == 10)
            e1b_inav_decode_ephemeris_word(&nav->eph, &word);
    }

    if ((nav->staging_mask & 0x3Eu) == 0x3Eu) {
        nav->staging_eph.eph_mask = 0x3Eu;
        if (nav->eph.ts_sec == 0.0)
            nav->staging_eph.ts_sec = ts_sec;
        nav->eph = nav->staging_eph;
        if (!nav->eph_from_rf || nav->committed_iodnav != nav->staging_iodnav) {
            nav->eph_arrival_s = ts_sec;
            nav->committed_iodnav = nav->staging_iodnav;
            nav->eph_from_rf = true;
        }
    }

    if (word.word_type == 5 && nav->staging_eph.toe.week != 0) {
        uint32_t wk = (uint32_t)nav->staging_eph.toe.week;
        double tow_a = (double)nav->staging_eph.tow + E1B_INAV_DECODE_LATENCY_SEC;
        while (tow_a >= 604800.0) {
            tow_a -= 604800.0;
            wk++;
        }
        nav->has_anchor = true;
        nav->anchor_week = wk;
        nav->anchor_tow_sec = tow_a;
        nav->anchor_trk_phase = trk_phase;
    }

    /* Feed CRC-24Q validated 40-bit OSNMA slice into subframe reassembler (RM-06) */
    {
        uint32_t page_tow = 0;
        if (nav->has_anchor) {
            double est_tow = (nav->anchor_tow_sec - E1B_INAV_DECODE_LATENCY_SEC) +
                             (trk_phase - nav->anchor_trk_phase);
            if (est_tow >= 0.0) {
                page_tow = (uint32_t)llround(est_tow) % 604800u;
            }
        } else {
            page_tow = (uint32_t)((nav->words_ok - 1ul) * 2ul) % 604800u;
        }
        galileo_osnma_feed_page(&nav->osnma, word.osnma_bits, page_tow);
        e1b_osnma_process_page(word.osnma_bits, nav->prn, nav->anchor_week, page_tow);
    }
    return word.word_type;
}
