#include "gr_fft.h"
#include "pffft.h"

#include <stdlib.h>

size_t gr_next_pow2(size_t x)
{
    size_t p = 1;
    while (p < x) p <<= 1;
    return p;
}

int gr_fft_init(gr_fft_t *fft, int n)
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

void gr_fft_free(gr_fft_t *fft)
{
    if (fft->work) { pffft_aligned_free(fft->work); fft->work = NULL; }
    if (fft->setup) { pffft_destroy_setup(fft->setup); fft->setup = NULL; }
}

void gr_fft_forward(gr_fft_t *fft, const gr_cf_t *in, gr_cf_t *out)
{
    pffft_transform_ordered(fft->setup, (const float *)in, (float *)out,
                            fft->work, PFFFT_FORWARD);
}

void gr_fft_inverse(gr_fft_t *fft, const gr_cf_t *in, gr_cf_t *out)
{
    pffft_transform_ordered(fft->setup, (const float *)in, (float *)out,
                            fft->work, PFFFT_BACKWARD);
}

gr_cf_t *gr_fft_alloc(int n)
{
    return (gr_cf_t *)pffft_aligned_malloc((size_t)n * sizeof(gr_cf_t));
}

void gr_fft_dealloc(gr_cf_t *p)
{
    if (p) pffft_aligned_free(p);
}
