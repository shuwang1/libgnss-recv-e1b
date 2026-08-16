/*
 * dsp.h — sample-domain DSP types and helpers.
 *
 * Complex samples are native C99 float complex (Complex_f_t): interleaved
 * {re, im} in memory, layout-compatible with PFFFT's float buffers and with
 * libgnss-util's Complex_float_t, so a Complex_f_t array can be passed to
 * PFFFT as (float *) and to the libgnss-util mixers without conversion.
 */
#ifndef E1B_DSP_H
#define E1B_DSP_H

#include <stddef.h>
#include <complex.h>

typedef float complex Complex_f_t;

/* Smallest power of two >= x. PFFFT needs a transform size that is a multiple
 * of 16 and factorable into 2,3,5; a power of two satisfies both. */
size_t e1b_next_pow2(size_t x);

static inline Complex_f_t e1b_cf(float re, float im) { return re + im * I; }

static inline Complex_f_t e1b_cf_mul(Complex_f_t a, Complex_f_t b)
{
    float ar = crealf(a), ai = cimagf(a);
    float br = crealf(b), bi = cimagf(b);
    return e1b_cf(ar * br - ai * bi, ar * bi + ai * br);
}

/* a * conj(b) */
static inline Complex_f_t e1b_cf_mul_conj(Complex_f_t a, Complex_f_t b)
{
    float ar = crealf(a), ai = cimagf(a);
    float br = crealf(b), bi = cimagf(b);
    return e1b_cf(ar * br + ai * bi, ai * br - ar * bi);
}

static inline float e1b_cf_norm_sqr(Complex_f_t a)
{
    return crealf(a) * crealf(a) + cimagf(a) * cimagf(a);
}

/* Index and value of the maximum of a float array. */
void e1b_max_with_idx(const float *v, size_t n, size_t *idx_out, float *max_out);

#endif /* E1B_DSP_H */
