/*
 * gr_fft.h — complex FFT plan cache over PFFFT.
 *
 * PFFFT complex transforms require N to be a multiple of 16 and factorable into
 * 2,3,5; we always use N = a power of two, which satisfies both. Buffers are
 * gr_cf_t arrays (interleaved re/im), passed to PFFFT as (float *).
 */
#ifndef GR_FFT_H
#define GR_FFT_H

#include <stddef.h>
#include "gr_dsp.h"

struct PFFFT_Setup; /* opaque */

typedef struct {
    int n;                      /* transform size (power of two)          */
    struct PFFFT_Setup *setup;  /* PFFFT complex setup                    */
    float *work;                /* aligned scratch (2*n floats)           */
} gr_fft_t;

/* Smallest power of two >= x. */
size_t gr_next_pow2(size_t x);

/* Create a plan of size n (must be a power of two >= 16). Returns 0 on success. */
int gr_fft_init(gr_fft_t *fft, int n);
void gr_fft_free(gr_fft_t *fft);

/* Forward transform, ordered output. in/out are gr_cf_t[n]; may alias. */
void gr_fft_forward(gr_fft_t *fft, const gr_cf_t *in, gr_cf_t *out);

/* Inverse transform, ordered; NOT normalized (divide by n if needed). */
void gr_fft_inverse(gr_fft_t *fft, const gr_cf_t *in, gr_cf_t *out);

/* Allocate/free 16-byte-aligned gr_cf_t buffers for PFFFT. */
gr_cf_t *gr_fft_alloc(int n);
void gr_fft_dealloc(gr_cf_t *p);

#endif /* GR_FFT_H */
