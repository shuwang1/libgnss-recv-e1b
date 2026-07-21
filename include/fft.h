/*
 * fft.h — complex FFT plan cache over PFFFT.
 *
 * PFFFT complex transforms require N to be a multiple of 16 and factorable into
 * 2,3,5; we always use N = a power of two, which satisfies both. Buffers are
 * e1b_cf_t arrays (interleaved re/im), passed to PFFFT as (float *).
 */
#ifndef E1B_FFT_H
#define E1B_FFT_H

#include <stddef.h>
#include "dsp.h"

struct PFFFT_Setup; /* opaque */

typedef struct {
    int n;                      /* transform size (power of two)          */
    struct PFFFT_Setup *setup;  /* PFFFT complex setup                    */
    float *work;                /* aligned scratch (2*n floats)           */
} e1b_fft_t;

/* Smallest power of two >= x. */
size_t e1b_next_pow2(size_t x);

/* Create a plan of size n (must be a power of two >= 16). Returns 0 on success. */
int e1b_fft_init(e1b_fft_t *fft, int n);
void e1b_fft_free(e1b_fft_t *fft);

/* Forward transform, ordered output. in/out are e1b_cf_t[n]; may alias. */
void e1b_fft_forward(e1b_fft_t *fft, const e1b_cf_t *in, e1b_cf_t *out);

/* Inverse transform, ordered; NOT normalized (divide by n if needed). */
void e1b_fft_inverse(e1b_fft_t *fft, const e1b_cf_t *in, e1b_cf_t *out);

/* Allocate/free 16-byte-aligned e1b_cf_t buffers for PFFFT. */
e1b_cf_t *e1b_fft_alloc(int n);
void e1b_fft_dealloc(e1b_cf_t *p);

#endif /* E1B_FFT_H */
