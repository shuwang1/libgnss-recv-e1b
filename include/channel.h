/*
 * channel.h — per-PRN Galileo E1-B channel: acquisition + tracking.
 *
 * Ported from gnss-rcv/src/channel.rs, restricted to the E1-B path and a
 * single-threaded, headless receiver: no E1-C pilot, no SBAS, no plotting/
 * shared-state, no GPS divergence gate. Retains the FLL/PLL/DLL loops, the
 * BOC(1,1) correlator, the carrier-aided code loop with rate-trim integrator,
 * the transmit-time bookkeeping and the Galileo half-rate false-lock monitor.
 */
#ifndef E1B_CHANNEL_H
#define E1B_CHANNEL_H

#include <stdbool.h>
#include "dsp.h"
#include "pffft.h"
#include "signal.h"
#include "inav.h"

typedef enum { E1B_ST_IDLE = 0, E1B_ST_ACQ, E1B_ST_TRACK } e1b_state_t;

typedef struct { double re, im; } e1b_cd_t;   /* double-precision complex */

/* Per-epoch tracking measurement (subset of models.rs Measurement). */
typedef struct {
    double cn0;
    double code_off_sec;   /* fractional code phase (s)                    */
    double carrier_cyc;    /* accumulated Doppler (cycles) within this lock */
    unsigned long lock_id; /* successful-acquisition count at snapshot      */
    double carrier_hz;     /* nominal carrier (Hz)                          */
    double trk_phase;      /* integer transmit-time: num_trk_periods*code_sec */
    double ts_sec;         /* receiver stream time of this snapshot         */
    double doppler_hz;
} e1b_measurement_t;

#define E1B_DOPPLER_SPREAD_HZ  12000.0
#define E1B_DOPPLER_SPREAD_BINS 75
#define E1B_PROMPT_RING 8

typedef struct {
    /* Identity / front-end */
    int prn;
    e1b_signal_e1b_t sig;
    double fc, fs, fi;
    bool invert_spectrum;

    double code_sec;       /* 4e-3                                          */
    int code_len;          /* 8184 BOC sub-chips                            */
    int code_sp;           /* samples per code period = round(fs*code_sec)  */
    double tau_dll;

    e1b_state_t state;

    /* Timing / counters */
    double ts_sec;
    int num_trk_periods;
    double num_tx_codes;
    int num_acq_periods;
    int num_idl_periods;
    unsigned num_acq_fails;
    double acq_cn0;

    /* Acquisition. e1b_cf_t is interleaved re/im, so an e1b_cf_t array is
     * handed to PFFFT as (float *); buffers come from pffft_aligned_malloc. */
    int acq_n;                 /* FFT size = next_pow2(2*code_sp)           */
    PFFFT_Setup *fft_setup;    /* PFFFT complex plan of size acq_n          */
    float *fft_work;           /* PFFFT scratch (2*acq_n floats)            */
    e1b_cf_t *replica_fft;      /* forward FFT of zero-padded ±1 replica     */
    float **sum_p;             /* [bins][code_sp] non-coherent accumulation */
    e1b_cf_t *acq_mix;          /* scratch: mixed window (acq_n)             */
    e1b_cf_t *acq_fftbuf;       /* scratch: FFT out (acq_n)                  */

    /* Tracking */
    float *prn_code;           /* resampled real (±1) replica (code_sp)     */
    e1b_cf_t *scratch;          /* mixed one-period scratch (code_sp)        */
    double doppler_hz;
    double code_off_sec;
    double code_rate_trim;
    unsigned disc_saturated_streak;
    double cn0;
    double accum_doppler_cyc;
    double phi;
    double err_phase;
    double sum_corr_e, sum_corr_l, sum_corr_p, sum_corr_noise;
    double tx_phase_ref_ts, tx_phase_ref;
    double last_code_off_samples;  /* last code_phase_offset value          */

    /* prompt history ring (double complex) for FLL + wrap bookkeeping */
    e1b_cd_t prompt[E1B_PROMPT_RING];
    int prompt_count;

    /* Navigation (I/NAV) decoder */
    e1b_inav_t nav;

    /* Stats */
    unsigned long locks;
    unsigned long trk_periods;
    unsigned long trk_streak, max_trk_streak;
    double peak_cn0, mean_cn0;
    double first_lock_ts;

    /* Current measurement snapshot */
    e1b_measurement_t meas;

    bool wants_acq;   /* idle backoff elapsed; waiting for a search slot */
    bool verbose;
} e1b_channel_t;

/* Acquisition concurrency cap (channel.rs MAX_CONCURRENT_ACQ). */
#define E1B_MAX_CONCURRENT_ACQ 8

/* Initialize a channel for `prn` at the given front-end params. Returns 0/-1. */
int e1b_channel_init(e1b_channel_t *ch, int prn, double fs, double fi,
                    bool invert_spectrum, bool verbose);
void e1b_channel_free(e1b_channel_t *ch);

/* Process one 2-code-period window (2*code_sp samples) at stream time ts_sec. */
void e1b_channel_process(e1b_channel_t *ch, const e1b_cf_t *window, double ts_sec);

bool e1b_channel_is_tracking(const e1b_channel_t *ch);
bool e1b_channel_is_acquiring(const e1b_channel_t *ch);
bool e1b_channel_wants_acq(const e1b_channel_t *ch);
void e1b_channel_admit_acquisition(e1b_channel_t *ch);
bool e1b_channel_ephemeris_complete(const e1b_channel_t *ch);

#endif /* E1B_CHANNEL_H */
