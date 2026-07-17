/*
 * gr_dsp.h — sample-domain DSP types and helpers.
 *
 * Ported from gnss-rcv/src/util.rs. Complex samples are stored as interleaved
 * {re, im} floats (gr_cf_t), layout-compatible with PFFFT's float buffers, so a
 * gr_cf_t array can be passed to PFFFT as (float *).
 */
#ifndef GR_DSP_H
#define GR_DSP_H

#include <stddef.h>

typedef struct { float re, im; } gr_cf_t;

static inline gr_cf_t gr_cf(float re, float im) { gr_cf_t c = { re, im }; return c; }

static inline gr_cf_t gr_cf_mul(gr_cf_t a, gr_cf_t b)
{
    return gr_cf(a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re);
}

/* a * conj(b) */
static inline gr_cf_t gr_cf_mul_conj(gr_cf_t a, gr_cf_t b)
{
    return gr_cf(a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im);
}

static inline float gr_cf_norm_sqr(gr_cf_t a) { return a.re * a.re + a.im * a.im; }

/* Sum of |v[i]|^2 over the block (double accumulator, matching util.rs). */
double gr_norm_square(const gr_cf_t *v, size_t n);
double gr_norm(const gr_cf_t *v, size_t n);

/* Index and value of the maximum of a float array. */
void gr_max_with_idx(const float *v, size_t n, size_t *idx_out, float *max_out);

/*
 * Complex conjugate correlation of two blocks: sum(a[i] * conj(b[i])), returned
 * in a double-precision accumulator (re,im). Mirrors util.rs correlate_vec.
 */
void gr_correlate(const gr_cf_t *a, const gr_cf_t *b, size_t n,
                  double *re_out, double *im_out);

/*
 * Mix `iq` in place by a complex exponential exp(-j(2*pi*doppler*n/fs + 2*pi*phi)),
 * n = 0..len-1. Phase recurrence in double, sample store in float. Mirrors
 * util.rs doppler_shift.
 */
void gr_doppler_shift(gr_cf_t *iq, size_t len, double doppler_hz, double phi, double fs);

#endif /* GR_DSP_H */
