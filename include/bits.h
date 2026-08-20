/*
 * bits.h — navigation-message bit-field helpers (MSB-first packed bits).
 * Ported from gnss-rcv/src/bits.rs.
 */
#ifndef E1B_BITS_H
#define E1B_BITS_H

#include <stdint.h>
#include <stddef.h>

/* Read `len` (<=32) bits at bit-offset `pos`, MSB-first, as unsigned. */
uint32_t getbitu(const uint8_t *buf, size_t pos, size_t len);

/* Read `len` bits at `pos` as a two's-complement signed value. */
static inline int32_t getbits(const uint8_t *buf, size_t pos, size_t len)
{
    uint32_t bits = getbitu(buf, pos, len);
    /* Sign-extend the len-bit field (two's complement). */
    uint32_t sign = (1u << (len - 1)) & bits;
    uint32_t mask = (0xffffffffu >> (len - 1)) << (len - 1);
    uint32_t res = sign ? (bits | mask) : (bits & ~mask);
    return (int32_t)res;
}

/* Read an unsigned value split across two bit ranges (hi first, then lo). */
static inline uint32_t getbitu2(const uint8_t *buf, size_t p1, size_t l1,
                                size_t p2, size_t l2)
{
    uint32_t hi = getbitu(buf, p1, l1);
    uint32_t lo = getbitu(buf, p2, l2);
    return (hi << l2) + lo;
}

/* Read a signed value split across two bit ranges (hi carries the sign). */
int32_t getbits2(const uint8_t *buf, size_t p1, size_t l1,
                 size_t p2, size_t l2);

/* Write `len` (<=32) bits of `data` at `pos`, MSB-first. */
void setbitu(uint8_t *buf, size_t pos, size_t len, uint32_t data);

/* XOR of all bits of v (even/odd parity). */
static inline uint8_t xor_bits(uint32_t v)
{
    return (uint8_t)(__builtin_popcount(v) & 1);
}

#endif /* E1B_BITS_H */
