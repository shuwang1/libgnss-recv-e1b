#include "channel.h"
#include "acquisition.h"
#include "tracking.h"
#include "constants.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

/* === tuning constants (from channel.rs) === */
#define T_IDLE         3.0
#define T_IDLE_MAX     30.0
#define ACQ_FAIL_GRACE 20u
#define B_DLL          0.5
#define DLL_DISC_GAIN_BOC 3.18

static double dll_tau(double disc_gain) { return 0.25 / (B_DLL * disc_gain); }

/* Resample the ±1 BOC replica to code_sp real samples (ZOH). */
static void resample_code(const E1B_Channel_t *ch, float *out)
{
    for (int i = 0; i < ch->code_sp; i++)
        out[i] = (float)ch->sig.code[(long)i * ch->code_len / ch->code_sp];
}

/* === lifecycle === */

int e1b_channel_init(E1B_Channel_t *ch, int prn, double fs, double fi,
                    bool invert_spectrum, bool verbose)
{
    memset(ch, 0, sizeof(*ch));
    if (e1b_signal_e1b_init(&ch->sig, prn) != 0)
        return -1;
    ch->prn = prn;
    ch->fc = E1B_L1_HZ;
    ch->fs = fs;
    ch->fi = fi;
    ch->invert_spectrum = invert_spectrum;
    ch->verbose = verbose;
    ch->code_sec = E1B_E1_CODE_PERIOD;
    ch->code_len = E1B_E1_CODE_LEN;
    /* Round (not truncate): fs from a "4.092M" CLI arg is 4091999.999... in
     * double, so truncation gives 16367 instead of 16368 and the period is one
     * sample short every code period (the code walks off in seconds). */
    ch->code_sp = (int)llround(fs * ch->code_sec);
    ch->tau_dll = dll_tau(DLL_DISC_GAIN_BOC);
    ch->state = E1B_ST_IDLE;
    ch->acq.n_fft = (int)e1b_next_pow2((size_t)2 * ch->code_sp);

    ch->acq.fft_setup = pffft_new_setup(ch->acq.n_fft, PFFFT_COMPLEX);
    ch->acq.fft_work  = (float *)pffft_aligned_malloc((size_t)2 * ch->acq.n_fft * sizeof(float));
    if (!ch->acq.fft_setup || !ch->acq.fft_work)
        goto fail;

    /* Acquisition replica: resampled ±1 code, zero-padded, forward FFT. */
    ch->acq.replica_fft = (Complex_f_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(Complex_f_t));
    Complex_f_t *rc = (Complex_f_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(Complex_f_t));
    if (!ch->acq.replica_fft || !rc) { pffft_aligned_free(rc); goto fail; }
    memset(rc, 0, (size_t)ch->acq.n_fft * sizeof(Complex_f_t));
    for (int i = 0; i < ch->code_sp; i++)
        rc[i] = e1b_cf((float)ch->sig.code[(long)i * ch->code_len / ch->code_sp], 0.0f);
    pffft_transform_ordered(ch->acq.fft_setup, (const float *)rc,
                            (float *)ch->acq.replica_fft, ch->acq.fft_work, PFFFT_FORWARD);
    pffft_aligned_free(rc);

    ch->acq.mix    = (Complex_f_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(Complex_f_t));
    ch->acq.fftbuf = (Complex_f_t *)pffft_aligned_malloc((size_t)ch->acq.n_fft * sizeof(Complex_f_t));
    ch->trk.prn_code = (float *)malloc((size_t)ch->code_sp * sizeof(float));
    ch->trk.scratch  = (Complex_f_t *)malloc((size_t)ch->code_sp * sizeof(Complex_f_t));
    if (!ch->acq.mix || !ch->acq.fftbuf || !ch->trk.prn_code || !ch->trk.scratch)
        goto fail;
    resample_code(ch, ch->trk.prn_code);

    e1b_inav_init(&ch->nav, prn);
    ch->state = E1B_ST_IDLE;
    ch->wants_acq = true;
    return 0;

fail:
    e1b_channel_free(ch);
    return -1;
}

void e1b_channel_free(E1B_Channel_t *ch)
{
    e1b_acq_free_grid(ch);
    pffft_aligned_free(ch->acq.replica_fft);  ch->acq.replica_fft = NULL;
    pffft_aligned_free(ch->acq.mix);          ch->acq.mix = NULL;
    pffft_aligned_free(ch->acq.fftbuf);       ch->acq.fftbuf = NULL;
    free(ch->trk.prn_code);                   ch->trk.prn_code = NULL;
    free(ch->trk.scratch);                    ch->trk.scratch = NULL;
    pffft_aligned_free(ch->acq.fft_work);     ch->acq.fft_work = NULL;
    if (ch->acq.fft_setup) { pffft_destroy_setup(ch->acq.fft_setup); ch->acq.fft_setup = NULL; }
}

/* === state queries === */

bool e1b_channel_is_tracking(const E1B_Channel_t *ch) { return ch->state == E1B_ST_TRACK; }
bool e1b_channel_is_acquiring(const E1B_Channel_t *ch) { return ch->state == E1B_ST_ACQ; }
bool e1b_channel_wants_acq(const E1B_Channel_t *ch)
{
    return ch->wants_acq && ch->state == E1B_ST_IDLE;
}
bool e1b_channel_ephemeris_complete(const E1B_Channel_t *ch)
{
    return e1b_ephemeris_is_valid(&ch->nav.eph);
}

/* === state transitions === */

void e1b_channel_idle_start(E1B_Channel_t *ch)
{
    if (ch->state == E1B_ST_TRACK && ch->verbose)
        LOG_W("E%02d: LOST cn0=%.1f ts=%.3f", ch->prn, ch->trk.cn0, ch->ts_sec);
    e1b_acq_free_grid(ch);
    ch->state = E1B_ST_IDLE;
    ch->num_idl_periods = 0;
    ch->trk.num_periods = 0;
    ch->acq.num_periods = 0;
}

void e1b_channel_tracking_start(E1B_Channel_t *ch, double doppler_hz, double cn0,
                                double code_off_sec, int code_offset_idx)
{
    if (ch->verbose)
        LOG_I("E%02d: LOCK cn0=%.1f dopp=%5.0f code_off=%4d ts=%.3f",
              ch->prn, cn0, doppler_hz, code_offset_idx, ch->ts_sec);
    e1b_tracking_init(ch);
    ch->state = E1B_ST_TRACK;
    ch->acq.num_fails = 0;
    ch->locks += 1;
    ch->trk_streak = 0;
    if (ch->first_lock_ts == 0.0) ch->first_lock_ts = ch->ts_sec;
    ch->trk.code_off_sec = code_off_sec;
    ch->trk.doppler_hz = doppler_hz;
    ch->trk.cn0 = cn0;
}

/* === idle === */

static void idle_process(E1B_Channel_t *ch)
{
    ch->num_idl_periods += 1;
    double idle = (ch->acq.num_fails <= ACQ_FAIL_GRACE)
        ? T_IDLE
        : fmin(T_IDLE * (ch->acq.num_fails - ACQ_FAIL_GRACE + 1), T_IDLE_MAX);
    if (ch->num_idl_periods * ch->code_sec > idle)
        ch->wants_acq = true;
}

/* === top-level dispatch === */

void e1b_channel_process(E1B_Channel_t *ch, const Complex_f_t *window, double ts_sec)
{
    ch->ts_sec = ts_sec;
    logger_set_sim_time(ts_sec);
    switch (ch->state) {
    case E1B_ST_ACQ:   e1b_acquisition_process(ch, window); break;
    case E1B_ST_TRACK: e1b_tracking_process(ch, window); break;
    case E1B_ST_IDLE:  idle_process(ch); break;
    }
}
