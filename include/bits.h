/*
 * bits.h — navigation-message bit-field helpers (MSB-first packed bits).
 * Ported from gnss-rcv/src/bits.rs.
 */
#ifndef E1B_BITS_H
#define E1B_BITS_H

#include <stdint.h>
#include <stddef.h>

/* Read `len` (<=32) bits at bit-offset `pos`, MSB-first, as unsigned. */
uint32_t e1b_getbitu(const uint8_t *buf, size_t pos, size_t len);

/* Read `len` bits at `pos` as a two's-complement signed value. */
int32_t e1b_getbits(const uint8_t *buf, size_t pos, size_t len);

/* Read an unsigned value split across two bit ranges (hi first, then lo). */
uint32_t e1b_getbitu2(const uint8_t *buf, size_t p1, size_t l1,
                     size_t p2, size_t l2);

/* Read a signed value split across two bit ranges (hi carries the sign). */
int32_t e1b_getbits2(const uint8_t *buf, size_t p1, size_t l1,
                    size_t p2, size_t l2);

/* Write `len` (<=32) bits of `data` at `pos`, MSB-first. */
void e1b_setbitu(uint8_t *buf, size_t pos, size_t len, uint32_t data);

/* XOR of all bits of v (even/odd parity). */
uint8_t e1b_xor_bits(uint32_t v);

#endif /* E1B_BITS_H */
