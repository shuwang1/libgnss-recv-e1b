#include "dsp.h"
#include <math.h>

size_t e1b_next_pow2(size_t x)
{
    size_t p = 1;
    while (p < x) p <<= 1;
    return p;
}

void e1b_max_with_idx(const float *v, size_t n, size_t *idx_out, float *max_out)
{
    float max = 0.0f;
    size_t idx = 0;
    for (size_t i = 0; i < n; i++) {
        if (v[i] > max) { max = v[i]; idx = i; }
    }
    if (idx_out) *idx_out = idx;
    if (max_out) *max_out = max;
}
