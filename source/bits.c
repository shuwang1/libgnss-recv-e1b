#include "bits.h"

uint32_t e1b_getbitu(const uint8_t *buf, size_t pos, size_t len)
{
    uint32_t bits = 0;
    for (size_t i = pos; i < pos + len; i++)
        bits = (bits << 1) | ((buf[i / 8] >> (7 - i % 8)) & 1u);
    return bits;
}

int32_t e1b_getbits(const uint8_t *buf, size_t pos, size_t len)
{
    uint32_t bits = e1b_getbitu(buf, pos, len);
    /* Sign-extend the len-bit field (two's complement). */
    uint32_t sign = (1u << (len - 1)) & bits;
    uint32_t mask = (0xffffffffu >> (len - 1)) << (len - 1);
    uint32_t res = sign ? (bits | mask) : (bits & ~mask);
    return (int32_t)res;
}

uint32_t e1b_getbitu2(const uint8_t *buf, size_t p1, size_t l1,
                     size_t p2, size_t l2)
{
    uint32_t hi = e1b_getbitu(buf, p1, l1);
    uint32_t lo = e1b_getbitu(buf, p2, l2);
    return (hi << l2) + lo;
}

int32_t e1b_getbits2(const uint8_t *buf, size_t p1, size_t l1,
                    size_t p2, size_t l2)
{
    if (e1b_getbitu(buf, p1, 1) != 0)
        return (e1b_getbits(buf, p1, l1) << l2) + (int32_t)e1b_getbitu(buf, p2, l2);
    return (int32_t)e1b_getbitu2(buf, p1, l1, p2, l2);
}

void e1b_setbitu(uint8_t *buf, size_t pos, size_t len, uint32_t data)
{
    if (len > 32)
        return;
    uint32_t mask = 1u << (len - 1);
    for (size_t i = pos; i < pos + len; i++) {
        uint8_t bit = (uint8_t)(1u << (7 - i % 8));
        if (data & mask)
            buf[i / 8] |= bit;
        else
            buf[i / 8] &= (uint8_t)~bit;
        mask >>= 1;
    }
}

uint8_t e1b_xor_bits(uint32_t v)
{
    return (uint8_t)(__builtin_popcount(v) & 1);
}
