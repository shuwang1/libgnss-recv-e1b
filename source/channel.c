#include "channel.h"
#include "acquisition.h"
#include "tracking.h"
#include "constants.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#ifdef _OPENMP
#include <omp.h>
#endif

/* === tuning constants (from channel.rs) === */
#define T_IDLE         3.0
#define T_IDLE_MAX     30.0
#define ACQ_FAIL_GRACE 20u
#define B_DLL          0.5
#define DLL_DISC_GAIN_BOC 3.18

static double dll_tau(double disc_gain) { return 0.25 / (B_DLL * disc_gain); }

/* === lifecycle === */

static int e1b_channel_init_common(E1B_Channel_t *ch, int prn, double fs, double fi,
                                   bool invert_spectrum, bool verbose, int loop_filter,
                                   bool alloc_acq, e1b_modulation_t modulation)
{
    memset(ch, 0, sizeof(*ch));
    if (e1b_signal_e1b_init(&ch->sig, prn) != 0)
        return -1;
    ch->prn = prn;
    ch->fc = E1B_L1_HZ;
    ch->fs = fs;
    ch->fi = fi;
    ch->invert_spectrum = invert_spectrum;
    ch->modulation = modulation;
    ch->verbose = verbose;
    ch->code_sec = E1B_E1_CODE_PERIOD;
    ch->code_len = E1B_E1_CODE_LEN;
    /* Round (not truncate): fs from a "4.092M" CLI arg is 4091999.999... in
     * double, so truncation gives 16367 instead of 16368 and the period is one
     * sample short every code period (the code walks off in seconds). */
    ch->code_sp = (int)llround(fs * ch->code_sec);
    ch->tau_dll = dll_tau(DLL_DISC_GAIN_BOC);
    ch->state = E1B_ST_IDLE;

    /* Initialize loop filter type selection */
    ch->trk.loop_filter = (e1b_loop_filter_t)loop_filter;
    
    /* Initialize Tustin loop filter state if selected.
     * Bandwidths match tracking.c: B_PLL_NARROW=5.0, B_DLL=0.5 */
    if (ch->trk.loop_filter == E1B_LOOP_FILTER_TUSTIN) {
        loop2_filter_init(&ch->trk.pll_tustin, 5.0, 1.0 / sqrt(2.0), 1.0);
        loop2_filter_init(&ch->trk.dll_tustin, 0.5, 1.0 / sqrt(2.0), 1.0);
    }

    if (alloc_acq) {
        /* Initialize libgnss-util acquisition compute workspace & config */
        ch->acq.cpt = acquisition_compute_create(ch->code_sp, E1B_DOPPLER_SPREAD_BINS);
        if (!ch->acq.cpt)
            goto fail;

        if (acquisition_init(&ch->acq.cfg, ch->acq.cpt, E1B_DOPPLER_SPREAD_BINS,
                             (float)E1B_DOPPLER_SPREAD_HZ, (float)ch->fi, (float)ch->fs) != 0)
            goto fail;

        /* Acquisition replica: resampled ±1 code, forward FFT into cpt->xcode */
        Complex_float_t *rc = (Complex_float_t *)malloc((size_t)ch->code_sp * sizeof(Complex_float_t));
        if (!rc) goto fail;
        for (int i = 0; i < ch->code_sp; i++)
            rc[i] = (float)ch->sig.code[(long)i * ch->code_len / ch->code_sp] + 0.0f * I;
        if (acquisition_set_code_replica(ch->acq.cpt, rc, ch->code_sp) != 0) {
            free(rc);
            goto fail;
        }
        free(rc);
    }

    /* The frozen correlator truncates fractional code phases to a bit index.
     * Use fine replicas (256 bits per BOC(1,1) subchip; 384 for CBOC so
     * each 1/12-chip BOC(6,1) cell is an integer 64 bits) to keep that
     * truncation bias well below the carrier wavelength. */
    int oversample = (modulation == E1B_MOD_CBOC) ? 384 : 256;
    size_t replica_len = (size_t)ch->code_len * (size_t)oversample;
    size_t code_words = (replica_len + 31) / 32;
    ch->trk.prn_code_bits = (uint32_t *)calloc(code_words, sizeof(uint32_t));
    if (!ch->trk.prn_code_bits)
        goto fail;
    for (int i = 0; i < ch->code_len; i++) {
        if (ch->sig.code[i] > 0) {
            for (int k = 0; k < oversample; k++) {
                size_t b = (size_t)i * (size_t)oversample + (size_t)k;
                ch->trk.prn_code_bits[b >> 5] |= 1u << (b & 31);
            }
        }
    }
    if (modulation == E1B_MOD_CBOC) {
        ch->trk.prn_code_bits_61 = (uint32_t *)calloc(code_words, sizeof(uint32_t));
        if (!ch->trk.prn_code_bits_61)
            goto fail;
        const int bits_per_chip = 2 * oversample;
        const int bits_per_sub = bits_per_chip / 12;
        for (int chip = 0; chip < E1B_E1_PRIMARY_LEN; chip++) {
            int c = ch->sig.code[2 * chip];
            for (int sub = 0; sub < 12; sub++) {
                if ((sub & 1) ? (-c < 0) : (c < 0))
                    continue;
                size_t b0 = (size_t)chip * (size_t)bits_per_chip +
                            (size_t)sub * (size_t)bits_per_sub;
                for (int k = 0; k < bits_per_sub; k++) {
                    size_t b = b0 + (size_t)k;
                    ch->trk.prn_code_bits_61[b >> 5] |= 1u << (b & 31);
                }
            }
        }
    }

    ch->trk.corr.code_len_chip = (int)replica_len;
    ch->trk.corr.code = ch->trk.prn_code_bits;

    e1b_inav_init(&ch->nav, prn);
    ch->state = E1B_ST_IDLE;
    ch->wants_acq = alloc_acq;
    return 0;

fail:
    e1b_channel_free(ch);
    return -1;
}

int e1b_channel_init(E1B_Channel_t *ch, int prn, double fs, double fi,
                    bool invert_spectrum, bool verbose, int loop_filter)
{
    return e1b_channel_init_common(ch, prn, fs, fi, invert_spectrum, verbose,
                                   loop_filter, true, E1B_MOD_BOC11);
}

int e1b_channel_init_ex(E1B_Channel_t *ch, int prn, double fs, double fi,
                        bool invert_spectrum, bool verbose, int loop_filter,
                        e1b_modulation_t modulation)
{
    return e1b_channel_init_common(ch, prn, fs, fi, invert_spectrum, verbose,
                                   loop_filter, true, modulation);
}

int e1b_channel_init_tracking_only(E1B_Channel_t *ch, int prn, double fs, double fi,
                                   bool invert_spectrum, bool verbose, int loop_filter)
{
    return e1b_channel_init_common(ch, prn, fs, fi, invert_spectrum, verbose,
                                   loop_filter, false, E1B_MOD_BOC11);
}

int e1b_channel_init_tracking_only_ex(E1B_Channel_t *ch, int prn, double fs, double fi,
                                      bool invert_spectrum, bool verbose, int loop_filter,
                                      e1b_modulation_t modulation)
{
    return e1b_channel_init_common(ch, prn, fs, fi, invert_spectrum, verbose,
                                   loop_filter, false, modulation);
}

void e1b_channel_free(E1B_Channel_t *ch)
{
    if (ch->acq.cpt) {
        acquisition_compute_destroy(ch->acq.cpt);
        ch->acq.cpt = NULL;
    }
    free(ch->trk.prn_code_bits);
    ch->trk.prn_code_bits = NULL;
    free(ch->trk.prn_code_bits_61);
    ch->trk.prn_code_bits_61 = NULL;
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

bool e1b_channel_is_healthy_for_pvt(const E1B_Channel_t *ch)
{
    if (!ch || !e1b_ephemeris_is_valid(&ch->nav.eph)) return false;
    /* Galileo OS SIS ICD Table 44: E1-B Signal Health Status (svhlth) == 0
     * (Signal OK) and E1-B Data Validity Status (e1b_dvs) == 0 (Navigation
     * data valid). */
    return (ch->nav.eph.svhlth == 0 && ch->nav.e1b_dvs == 0);
}

/* === state transitions === */

void e1b_channel_idle_start(E1B_Channel_t *ch)
{
    if (ch->state == E1B_ST_TRACK && ch->verbose)
        LOG_W("E%02d: LOST cn0=%.1f ts=%.3f", ch->prn, ch->trk.cn0, ch->ts_sec);
    e1b_acq_reset_grid( &ch->acq );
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
    
    e1b_tracking_init( &ch->trk );

    memset(&ch->meas, 0, sizeof(ch->meas));
    e1b_inav_reset(&ch->nav);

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
#ifdef _OPENMP
    if (!omp_in_parallel())
#endif
        logger_set_sim_time(ts_sec);
    switch (ch->state) {
    case E1B_ST_ACQ: {
        e1b_acq_result_t r;
        if ( e1b_acquisition_process( &ch->acq, window, ch->code_sec, ch->code_len, &r ) ) {
            if ( r.locked )
                e1b_channel_tracking_start( ch, r.doppler_hz, r.cn0,
                                            r.code_off_sec, r.code_offset_idx );
            else if ( r.pending_confirm )
            {
                /* One qualifying dwell is not yet a detection, and it is not a
                 * miss either: idle would cost T_IDLE (3 s), so clear the
                 * surface and take a second, independent look on the next
                 * dwell's samples instead. */
                e1b_acq_reset_grid( &ch->acq );
                ch->acq.num_periods = 0;
            }
            else
                e1b_channel_idle_start( ch );
        }
        break;
    }
    case E1B_ST_TRACK: e1b_tracking_process(ch, window); break;
    case E1B_ST_IDLE:  idle_process(ch); break;
    }
}

void e1b_channel_coast(E1B_Channel_t *ch, uint64_t dropped_samples)
{
    if (!ch || ch->state != E1B_ST_TRACK) return;
    e1b_tracking_coast(ch, dropped_samples);
}
