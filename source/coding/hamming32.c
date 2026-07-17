#include "coding/hamming32.h"
#include <stddef.h>

static const uint32_t hamming[ 6 ] = {
    0xBB1F3480, 0x5D8F9A40, 0xAEC7CD00,
    0x5763E680, 0x6BB1F340, 0x8B7A89C0 };

static const uint32_t bmask[ 6 ] = {
    0x3B1F3480u, 0x1D8F9A40u, 0x2EC7CD00u,
    0x1763E680u, 0x2BB1F340u, 0x0B7A89C0u };

#if defined(__GNUC__) || defined(__clang__)
#define calc_parity(v) __builtin_parity(v)
#elif defined(_MSC_VER)
#include <intrin.h>
#define calc_parity(v) (__popcnt(v) & 1)
#else
static inline int calc_parity(uint32_t v) {
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v &= 0xf;
    return (0x6996 >> v) & 1;
}
#endif

int decode_l1ca_word(uint8_t *data, uint32_t word)
{
    unsigned int parity = 0;
    
    if (word & 0x40000000) word ^= 0x3FFFFFFF;
    
    for (size_t i = 0; i < 6; i++) {
        parity <<= 1;
        parity ^= calc_parity(word & hamming[i]);
    }
    
    if (parity != (word & 0x3F)) return 0;
    
    for (size_t i = 0; i < 3; i++) {
        data[i] = (unsigned char)(word >> (22 - i * 8));
    }
    return 1;
}

uint32_t calc_hamming32_checksum(uint32_t sbfm_word, int nib)
{
    uint32_t D = sbfm_word & 0x3FFFFFC0U;
    uint32_t b29 = (sbfm_word >> 31) & 0x1U;
    uint32_t b30 = (sbfm_word >> 30) & 0x1U;
    uint32_t d = D;

    if (b30) d ^= 0x3FFFFFC0U;

    if (nib) {
        if ((b30 + calc_parity(bmask[4] & d)) % 2) d ^= (0x1UL << 6);
        if ((b29 + calc_parity(bmask[5] & d)) % 2) d ^= (0x1UL << 7);
        D = d;
        if (b30) D ^= 0x3FFFFFC0U;
    }
    
    uint32_t wordj = D;

    wordj |= ((b29 + calc_parity(bmask[0] & d)) % 2) << 5;
    wordj |= ((b30 + calc_parity(bmask[1] & d)) % 2) << 4;
    wordj |= ((b29 + calc_parity(bmask[2] & d)) % 2) << 3;
    wordj |= ((b30 + calc_parity(bmask[3] & d)) % 2) << 2;
    wordj |= ((b30 + calc_parity(bmask[4] & d)) % 2) << 1;
    wordj |= ((b29 + calc_parity(bmask[5] & d)) % 2);

    return wordj & 0x3FFFFFFFU;
}

/* GPS/QZS L1CA parity check function */
