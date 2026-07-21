#include "fft.h"
#include "pffft.h"

#include <stdlib.h>

size_t e1b_next_pow2(size_t x)
{
    size_t p = 1;
    while (p < x) p <<= 1;
    return p;
}

int e1b_fft_init(e1b_fft_t *fft, int n)
{
    fft->n = n;
    fft->setup = pffft_new_setup(n, PFFFT_COMPLEX);
    if (!fft->setup)
        return -1;
    fft->work = (float *)pffft_aligned_malloc((size_t)2 * n * sizeof(float));
    if (!fft->work) {
        pffft_destroy_setup(fft->setup);
        fft->setup = NULL;
        return -1;
    }
    return 0;
}

void e1b_fft_free(e1b_fft_t *fft)
{
    if (fft->work) { pffft_aligned_free(fft->work); fft->work = NULL; }
    if (fft->setup) { pffft_destroy_setup(fft->setup); fft->setup = NULL; }
}

void e1b_fft_forward(e1b_fft_t *fft, const e1b_cf_t *in, e1b_cf_t *out)
{
    pffft_transform_ordered(fft->setup, (const float *)in, (float *)out,
                            fft->work, PFFFT_FORWARD);
}

void e1b_fft_inverse(e1b_fft_t *fft, const e1b_cf_t *in, e1b_cf_t *out)
{
    pffft_transform_ordered(fft->setup, (const float *)in, (float *)out,
                            fft->work, PFFFT_BACKWARD);
}

e1b_cf_t *e1b_fft_alloc(int n)
{
    return (e1b_cf_t *)pffft_aligned_malloc((size_t)n * sizeof(e1b_cf_t));
}

void e1b_fft_dealloc(e1b_cf_t *p)
{
    if (p) pffft_aligned_free(p);
}
