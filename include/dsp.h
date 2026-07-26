/*
 * dsp.h — sample-domain DSP types and helpers.
 *
 * Ported from gnss-rcv/src/util.rs. Complex samples are stored as interleaved
 * {re, im} floats (e1b_cf_t), layout-compatible with PFFFT's float buffers, so a
 * e1b_cf_t array can be passed to PFFFT as (float *).
 */
#ifndef E1B_DSP_H
#define E1B_DSP_H

#include <stddef.h>

typedef struct { float re, im; } e1b_cf_t;

/* Smallest power of two >= x. PFFFT needs a transform size that is a multiple
 * of 16 and factorable into 2,3,5; a power of two satisfies both. */
size_t e1b_next_pow2(size_t x);

static inline e1b_cf_t e1b_cf(float re, float im) { e1b_cf_t c = { re, im }; return c; }

static inline e1b_cf_t e1b_cf_mul(e1b_cf_t a, e1b_cf_t b)
{
    return e1b_cf(a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re);
}

/* a * conj(b) */
static inline e1b_cf_t e1b_cf_mul_conj(e1b_cf_t a, e1b_cf_t b)
{
    return e1b_cf(a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im);
}

static inline float e1b_cf_norm_sqr(e1b_cf_t a) { return a.re * a.re + a.im * a.im; }

/* Sum of |v[i]|^2 over the block (double accumulator, matching util.rs). */
double e1b_norm_square(const e1b_cf_t *v, size_t n);
double e1b_norm(const e1b_cf_t *v, size_t n);

/* Index and value of the maximum of a float array. */
void e1b_max_with_idx(const float *v, size_t n, size_t *idx_out, float *max_out);

/*
 * Complex conjugate correlation of two blocks: sum(a[i] * conj(b[i])), returned
 * in a double-precision accumulator (re,im). Mirrors util.rs correlate_vec.
 */
void e1b_correlate(const e1b_cf_t *a, const e1b_cf_t *b, size_t n,
                  double *re_out, double *im_out);

/*
 * Mix `iq` in place by a complex exponential exp(-j(2*pi*doppler*n/fs + 2*pi*phi)),
 * n = 0..len-1. Phase recurrence in double, sample store in float. Mirrors
 * util.rs doppler_shift.
 */
void e1b_doppler_shift(e1b_cf_t *iq, size_t len, double doppler_hz, double phi, double fs);

#endif /* E1B_DSP_H */
