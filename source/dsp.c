#include "dsp.h"
#include <math.h>

size_t e1b_next_pow2(size_t x)
{
    size_t p = 1;
    while (p < x) p <<= 1;
    return p;
}

double e1b_norm_square(const e1b_cf_t *v, size_t n)
{
    double sum = 0.0;
    for (size_t i = 0; i < n; i++)
        sum += (double)e1b_cf_norm_sqr(v[i]);
    return sum;
}

double e1b_norm(const e1b_cf_t *v, size_t n)
{
    return sqrt(e1b_norm_square(v, n));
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

void e1b_correlate(const e1b_cf_t *a, const e1b_cf_t *b, size_t n,
                  double *re_out, double *im_out)
{
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < n; i++) {
        /* a * conj(b) */
        re += (double)a[i].re * b[i].re + (double)a[i].im * b[i].im;
        im += (double)a[i].im * b[i].re - (double)a[i].re * b[i].im;
    }
    if (re_out) *re_out = re;
    if (im_out) *im_out = im;
}

void e1b_doppler_shift(e1b_cf_t *iq, size_t len, double doppler_hz, double phi, double fs)
{
    /* Mix by phase recurrence: sample n *= exp(-j(2*pi*doppler*n/fs + 2*pi*phi)).
     * The recurrence stays double; the store is float (matching util.rs). */
    const double two_pi = 2.0 * M_PI;
    double step_ang = -two_pi * doppler_hz / fs;
    double step_re = cos(step_ang), step_im = sin(step_ang);
    double c_ang = -two_pi * phi;
    double c_re = cos(c_ang), c_im = sin(c_ang);
    for (size_t n = 0; n < len; n++) {
        float sr = iq[n].re, si = iq[n].im;
        iq[n].re = (float)(sr * c_re - si * c_im);
        iq[n].im = (float)(sr * c_im + si * c_re);
        /* c *= step */
        double nr = c_re * step_re - c_im * step_im;
        double ni = c_re * step_im + c_im * step_re;
        c_re = nr; c_im = ni;
    }
}
