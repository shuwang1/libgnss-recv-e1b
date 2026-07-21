/* inav.c — Galileo E1-B I/NAV decoder (port of galileo_inav.rs + fec.rs). */
#include "inav.h"
#include "constants.h"

#include <string.h>
#include <math.h>

/* Shared K=7 r=1/2 convolutional code (G1=171o, G2=133o, G2 inverted). */
#define G1 0171u
#define G2 0133u
#define G2_INVERTED 1u

static const uint8_t PREAMBLE[E1B_INAV_PREAMBLE_LEN] = {0,1,0,1,1,0,0,0,0,0};

static inline uint8_t parity(uint32_t x) { return (uint8_t)(__builtin_popcount(x) & 1); }

/* --- CRC-24Q (poly 0x1864CFB, init 0), MSB-first over a bit slice (fec.rs). --- */
uint32_t e1b_inav_crc24q(const uint8_t *bits, int nbits)
{
    const uint32_t POLY = 0x00864CFBu; /* 0x1864CFB without the implicit x^24 */
    uint32_t crc = 0;
    for (int i = 0; i < nbits; i++) {
        uint32_t fb = ((crc >> 23) & 1u) ^ (bits[i] & 1u);
        crc = (crc << 1) & 0xFFFFFFu;
        if (fb) crc ^= POLY;
    }
    return crc;
}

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

/* --- field readers over one-bit-per-byte word (0-indexed pos) --- */
static uint32_t ubits(const uint8_t *bits, int pos, int len)
{
    uint32_t v = 0;
    for (int i = 0; i < len; i++) v = (v << 1) | (bits[pos + i] & 1u);
    return v;
}
static int32_t sbits(const uint8_t *bits, int pos, int len)
{
    int shift = 32 - len;
    return ((int32_t)(ubits(bits, pos, len) << shift)) >> shift;
}
static uint8_t reverse8(uint8_t v)
{
    v = (uint8_t)((v >> 4) | (v << 4));
    v = (uint8_t)(((v & 0xCC) >> 2) | ((v & 0x33) << 2));
    v = (uint8_t)(((v & 0xAA) >> 1) | ((v & 0x55) << 1));
    return v;
}

void e1b_inav_decode_ephemeris_word(e1b_ephemeris_t *e, const e1b_inav_word_t *word)
{
    const uint8_t *b = word->bits;
    /* helpers using 1-indexed ICD positions */
    #define U(start, len) ubits(b, (start) - 1, (len))
    #define S(start, len) ((double)sbits(b, (start) - 1, (len)))

    if (word->word_type >= 1 && word->word_type <= 5)
        e->eph_mask |= (uint8_t)(1u << word->word_type);

    switch (word->word_type) {
    case 1:
        e->iode = U(7, 10);
        e->toe = U(17, 14) * 60;
        e->m0 = S(31, 32) * E1B_P2_31 * E1B_SC2RAD;
        e->ecc = (double)U(63, 32) * E1B_P2_33;
        {
            double sqrt_a = (double)U(95, 32) * E1B_P2_19;
            e->a = sqrt_a * sqrt_a;
        }
        break;
    case 2:
        e->omg0 = S(17, 32) * E1B_P2_31 * E1B_SC2RAD;
        e->i0 = S(49, 32) * E1B_P2_31 * E1B_SC2RAD;
        e->omg = S(81, 32) * E1B_P2_31 * E1B_SC2RAD;
        e->i_dot = S(113, 14) * E1B_P2_43 * E1B_SC2RAD;
        break;
    case 3:
        e->omg_dot = S(17, 24) * E1B_P2_43 * E1B_SC2RAD;
        e->deln = S(41, 16) * E1B_P2_43 * E1B_SC2RAD;
        e->cuc = S(57, 16) * E1B_P2_29;
        e->cus = S(73, 16) * E1B_P2_29;
        e->crc = S(89, 16) * E1B_P2_5;
        e->crs = S(105, 16) * E1B_P2_5;
        break;
    case 4:
        e->cic = S(23, 16) * E1B_P2_29;
        e->cis = S(39, 16) * E1B_P2_29;
        e->toc = U(55, 14) * 60;
        e->f0 = S(69, 31) * E1B_P2_34;
        e->f1 = S(100, 21) * E1B_P2_46;
        e->f2 = S(121, 6) * E1B_P2_59;
        break;
    case 5:
        e->ai0 = (double)U(7, 11) * E1B_P2_2;
        e->ai1 = S(18, 11) * E1B_P2_8;
        e->ai2 = S(29, 14) * E1B_P2_15;
        e->iono_storm = (uint8_t)(reverse8((uint8_t)U(43, 5)) >> 3);
        e->gal_iono_valid = true;
        e->tgd = S(48, 10) * E1B_P2_32;
        e->week = U(74, 12);
        e->tow = U(86, 20);
        break;
    case 10:
        e->a0g = S(87, 16) * E1B_P2_35;
        e->a1g = S(103, 12) * E1B_P2_51;
        e->t0g = U(115, 8) * 3600;
        e->wn0g = U(123, 6);
        e->ggto_valid = true;
        break;
    default:
        break;
    }
    #undef U
    #undef S
}

/* --- encoder (inverse; for tests / synth) --- */
static void set_word_bits(uint8_t *bits, int start, int len, int64_t val)
{
    uint64_t u = (uint64_t)val;
    for (int i = 0; i < len; i++)
        bits[start - 1 + i] = (uint8_t)((u >> (len - 1 - i)) & 1u);
}

void e1b_inav_encode_word(const e1b_ephemeris_t *e, uint8_t wt, e1b_inav_word_t *out)
{
    memset(out->bits, 0, sizeof(out->bits));
    out->word_type = wt;
    #define R(x) ((int64_t)llround(x))
    set_word_bits(out->bits, 1, 6, wt);
    switch (wt) {
    case 1:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 17, 14, e->toe / 60);
        set_word_bits(out->bits, 31, 32, R(e->m0 / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 63, 32, R(e->ecc / E1B_P2_33));
        set_word_bits(out->bits, 95, 32, R(sqrt(e->a) / E1B_P2_19));
        break;
    case 2:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 17, 32, R(e->omg0 / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 49, 32, R(e->i0 / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 81, 32, R(e->omg / (E1B_P2_31 * E1B_SC2RAD)));
        set_word_bits(out->bits, 113, 14, R(e->i_dot / (E1B_P2_43 * E1B_SC2RAD)));
        break;
    case 3:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 17, 24, R(e->omg_dot / (E1B_P2_43 * E1B_SC2RAD)));
        set_word_bits(out->bits, 41, 16, R(e->deln / (E1B_P2_43 * E1B_SC2RAD)));
        set_word_bits(out->bits, 57, 16, R(e->cuc / E1B_P2_29));
        set_word_bits(out->bits, 73, 16, R(e->cus / E1B_P2_29));
        set_word_bits(out->bits, 89, 16, R(e->crc / E1B_P2_5));
        set_word_bits(out->bits, 105, 16, R(e->crs / E1B_P2_5));
        break;
    case 4:
        set_word_bits(out->bits, 7, 10, e->iode);
        set_word_bits(out->bits, 23, 16, R(e->cic / E1B_P2_29));
        set_word_bits(out->bits, 39, 16, R(e->cis / E1B_P2_29));
        set_word_bits(out->bits, 55, 14, e->toc / 60);
        set_word_bits(out->bits, 69, 31, R(e->f0 / E1B_P2_34));
        set_word_bits(out->bits, 100, 21, R(e->f1 / E1B_P2_46));
        set_word_bits(out->bits, 121, 6, R(e->f2 / E1B_P2_59));
        break;
    case 5:
        set_word_bits(out->bits, 7, 11, R(e->ai0 / E1B_P2_2));
        set_word_bits(out->bits, 18, 11, R(e->ai1 / E1B_P2_8));
        set_word_bits(out->bits, 29, 14, R(e->ai2 / E1B_P2_15));
        set_word_bits(out->bits, 43, 5, (int64_t)(reverse8((uint8_t)(e->iono_storm << 3))));
        set_word_bits(out->bits, 48, 10, R(e->tgd / E1B_P2_32));
        set_word_bits(out->bits, 74, 12, e->week);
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
    uint32_t crc = e1b_inav_crc24q(page, 196);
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
}

void e1b_inav_reset(e1b_inav_t *nav)
{
    nav->nbuf = 0;
    nav->n_seen = 0;
    nav->have_pending = false;
    nav->has_anchor = false;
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

/* Strip preamble, undo ambiguity, de-interleave + Viterbi -> 114-bit frame. */
static void decode_page_part(const uint8_t *part, uint8_t pol, uint8_t alt,
                             uint8_t parity0, uint8_t *frame114)
{
    uint8_t encoded[240], deint[240], bits120[120];
    for (int j = 0; j < 240; j++)
        encoded[j] = part[E1B_INAV_PREAMBLE_LEN + j] ^ pol
                   ^ (alt & ((parity0 + (uint8_t)j) & 1));
    e1b_inav_deinterleave(encoded, deint);
    e1b_inav_viterbi_decode(deint, 120, bits120);
    memcpy(frame114, bits120, 114);
}

/* Assemble even+odd -> 228-bit page, CRC check, extract word. Returns 1 on a
 * CRC-valid word. */
static int assemble(e1b_inav_t *nav, const uint8_t *frame114, e1b_inav_word_t *out)
{
    if (frame114[0] == 0) {                 /* even page part: hold it */
        memcpy(nav->pending, frame114, 114);
        nav->have_pending = true;
        return 0;
    }
    if (!nav->have_pending) return 0;        /* odd without even */
    uint8_t page[228];
    memcpy(&page[0], nav->pending, 114);
    memcpy(&page[114], frame114, 114);
    nav->have_pending = false;
    if (e1b_inav_crc24q(page, 196) != bits_to_u32(&page[196], 24))
        return 0;
    memcpy(&out->bits[0], &page[2], 112);    /* Data k */
    memcpy(&out->bits[112], &page[116], 16); /* Data j */
    out->word_type = (uint8_t)bits_to_u32(&out->bits[0], 6);
    return 1;
}

/* push one symbol; returns 1 (and fills *out) on a CRC-valid word */
static int push_symbol(e1b_inav_t *nav, uint8_t sym, e1b_inav_word_t *out)
{
    if (nav->nbuf >= (int)sizeof(nav->buf)) {
        /* safety: should not happen (buf drains at each part) */
        memmove(nav->buf, nav->buf + 1, (size_t)(nav->nbuf - 1));
        nav->nbuf--;
    }
    nav->buf[nav->nbuf++] = sym & 1;
    nav->n_seen++;
    if (nav->nbuf < E1B_INAV_PAGE_PART_SYMBOLS)
        return 0;

    uint8_t parity0 = (uint8_t)((nav->n_seen - (uint64_t)nav->nbuf) & 1);
    uint8_t pol, alt;
    if (!match_preamble(nav->buf, parity0, &pol, &alt)) {
        memmove(nav->buf, nav->buf + 1, (size_t)(nav->nbuf - 1));
        nav->nbuf--;
        return 0;
    }
    uint8_t frame114[114];
    decode_page_part(nav->buf, pol, alt, parity0, frame114);
    /* drain the consumed 250-symbol part */
    int rem = nav->nbuf - E1B_INAV_PAGE_PART_SYMBOLS;
    memmove(nav->buf, nav->buf + E1B_INAV_PAGE_PART_SYMBOLS, (size_t)rem);
    nav->nbuf = rem;
    return assemble(nav, frame114, out);
}

int e1b_inav_feed(e1b_inav_t *nav, double prompt_re, double ts_sec, double trk_phase)
{
    uint8_t sym = (prompt_re >= 0.0) ? 1 : 0;
    e1b_inav_word_t word;
    if (!push_symbol(nav, sym, &word))
        return 0;

    nav->words_ok++;
    if (nav->eph.ts_sec == 0.0)
        nav->eph.ts_sec = ts_sec;
    e1b_inav_decode_ephemeris_word(&nav->eph, &word);

    if (word.word_type == 5 && nav->eph.week != 0) {
        nav->has_anchor = true;
        nav->anchor_week = nav->eph.week;
        nav->anchor_tow_sec = (double)nav->eph.tow + E1B_INAV_DECODE_LATENCY_SEC;
        nav->anchor_trk_phase = trk_phase;
    }
    return word.word_type;
}
