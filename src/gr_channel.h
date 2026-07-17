/*
 * gr_channel.h — per-PRN Galileo E1-B channel: acquisition + tracking.
 *
 * Ported from gnss-rcv/src/channel.rs, restricted to the E1-B path and a
 * single-threaded, headless receiver: no E1-C pilot, no SBAS, no plotting/
 * shared-state, no GPS divergence gate. Retains the FLL/PLL/DLL loops, the
 * BOC(1,1) correlator, the carrier-aided code loop with rate-trim integrator,
 * the transmit-time bookkeeping and the Galileo half-rate false-lock monitor.
 */
#ifndef GR_CHANNEL_H
#define GR_CHANNEL_H

#include <stdbool.h>
#include "gr_dsp.h"
#include "gr_fft.h"
#include "gr_signal.h"
#include "gr_inav.h"

typedef enum { GR_ST_IDLE = 0, GR_ST_ACQ, GR_ST_TRACK } gr_state_t;

typedef struct { double re, im; } gr_cd_t;   /* double-precision complex */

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
} gr_measurement_t;

#define GR_DOPPLER_SPREAD_HZ  12000.0
#define GR_DOPPLER_SPREAD_BINS 75
#define GR_PROMPT_RING 8

typedef struct {
    /* Identity / front-end */
    int prn;
    gr_signal_e1b_t sig;
    double fc, fs, fi;
    bool invert_spectrum;

    double code_sec;       /* 4e-3                                          */
    int code_len;          /* 8184 BOC sub-chips                            */
    int code_sp;           /* samples per code period = round(fs*code_sec)  */
    double tau_dll;

    gr_state_t state;

    /* Timing / counters */
    double ts_sec;
    int num_trk_periods;
    double num_tx_codes;
    int num_acq_periods;
    int num_idl_periods;
    unsigned num_acq_fails;
    double acq_cn0;

    /* Acquisition */
    int acq_n;                 /* FFT size = next_pow2(2*code_sp)           */
    gr_fft_t fft;
    gr_cf_t *replica_fft;      /* forward FFT of zero-padded ±1 replica     */
    float **sum_p;             /* [bins][code_sp] non-coherent accumulation */
    gr_cf_t *acq_mix;          /* scratch: mixed window (acq_n)             */
    gr_cf_t *acq_fftbuf;       /* scratch: FFT out (acq_n)                  */

    /* Tracking */
    float *prn_code;           /* resampled real (±1) replica (code_sp)     */
    gr_cf_t *scratch;          /* mixed one-period scratch (code_sp)        */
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
    gr_cd_t prompt[GR_PROMPT_RING];
    int prompt_count;

    /* Navigation (I/NAV) decoder */
    gr_inav_t nav;

    /* Stats */
    unsigned long locks;
    unsigned long trk_periods;
    unsigned long trk_streak, max_trk_streak;
    double peak_cn0, mean_cn0;
    double first_lock_ts;

    /* Current measurement snapshot */
    gr_measurement_t meas;

    bool wants_acq;   /* idle backoff elapsed; waiting for a search slot */
    bool verbose;
} gr_channel_t;

/* Acquisition concurrency cap (channel.rs MAX_CONCURRENT_ACQ). */
#define GR_MAX_CONCURRENT_ACQ 8

/* Initialize a channel for `prn` at the given front-end params. Returns 0/-1. */
int gr_channel_init(gr_channel_t *ch, int prn, double fs, double fi,
                    bool invert_spectrum, bool verbose);
void gr_channel_free(gr_channel_t *ch);

/* Process one 2-code-period window (2*code_sp samples) at stream time ts_sec. */
void gr_channel_process(gr_channel_t *ch, const gr_cf_t *window, double ts_sec);

bool gr_channel_is_tracking(const gr_channel_t *ch);
bool gr_channel_is_acquiring(const gr_channel_t *ch);
bool gr_channel_wants_acq(const gr_channel_t *ch);
void gr_channel_admit_acquisition(gr_channel_t *ch);
bool gr_channel_ephemeris_complete(const gr_channel_t *ch);

#endif /* GR_CHANNEL_H */
