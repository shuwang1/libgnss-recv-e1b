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
#include <complex.h>

#include "dsp.h"
#include "pffft.h"
#include "signal.h"
#include "inav.h"
#include "correlators.h"
#include "tracking_loop_nco.h"

typedef enum { E1B_ST_IDLE = 0, E1B_ST_ACQ, E1B_ST_TRACK } e1b_state_t;

typedef enum {
    E1B_MOD_BOC11 = 0,
    E1B_MOD_CBOC = 1
} e1b_modulation_t;

/** @brief Loop filter type selection for E1B tracking loops. */
typedef enum {
    E1B_LOOP_FILTER_DEFAULT = 0, /**< Current implementation (K&H PLL + custom PI rate-trim DLL) */
    E1B_LOOP_FILTER_KH = 1,      /**< Standard K&H for both PLL and DLL */
    E1B_LOOP_FILTER_TUSTIN = 2   /**< Tustin bilinear z-transform for both PLL and DLL */
} e1b_loop_filter_t;

typedef double complex Complex_t;   /* double-precision complex */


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

#define E1B_DOPPLER_SPREAD_HZ      (11975.0)
/* 480 bins over +/-11975 Hz -> 2*11975/479 = 50.000 Hz exact step:
 *  - worst-case post-acquisition residual is 25 Hz (well inside the 4 ms
 *    Costas FLL's +/-125 Hz unambiguous range; 75 bins gave 324 Hz steps),
 *  - keeps the bin count smooth in 2/3/5 (480 = 2^5*3*5; 481 = 13*37 fails
 *    PFFFT/grid constraints), and
 *  - divides the 4 ms FFT bin spacing (250.0 Hz) by an exact integer M=5,
 *    activating libgnss-util's exact DFT circular-shift fast path (5 forward
 *    FFTs per dwell instead of 480, a 98.96% reduction). */
#define E1B_DOPPLER_SPREAD_BINS    (480)
#define E1B_PROMPT_RING            (8)

#include "acquisition_compute_1d.h"
#include "acquisition_config.h"
#include "peak_search.h"

/* --- Acquisition sub-state (valid only in E1B_ST_ACQ) --- */
typedef struct {
    Acquisition_Compute_t *cpt;  /* SIMD-aligned compute workspace & PFFFT plan */
    Acquisition_Config_t cfg;    /* Acquisition search configuration */
    int num_periods;
    unsigned num_fails;
    double cn0;
    double pspr;
    double pnr;
    /* Winning Doppler bin of the previous completed dwell, kept so a decision
     * needs two consecutive dwells to agree (see CONFIRM_ in acquisition.c).
     * Deliberately NOT cleared by the grid/admission resets: those fire on
     * every failed dwell, and the memory has to survive the idle gap between
     * two searches of the same channel. */
    int  last_peak_bin;
    bool have_last_peak;
    int  pending_streak;   /* consecutive qualified-but-unconfirmed dwells */
} E1B_Acquisition_t;

/* --- Tracking sub-state (valid only in E1B_ST_TRACK) --- */
typedef struct {
    
    uint32_t *prn_code_bits;   /* bit-packed ±1 BOC replica (code_len bits) */
    uint32_t *prn_code_bits_61;/* bit-packed ±1 BOC(6,1) replica for CBOC   */
    Correlator_t corr;         /* fused carrier+code P/E/L/noise correlator */
    double doppler_hz;
    double code_off_sec;
    double code_rate_trim;
    unsigned disc_saturated_streak;
    double cn0;
    double accum_doppler_cyc;
    double phi;
    double err_phase;
    double mean_prompt_pwr;
    unsigned weak_prompt_streak;
    double err_code_prev_kh;   /* F05: previous KH DLL code error [s] — the
                                * dll_2nd_order_nco() filter needs [prev, curr]
                                * history; reset in e1b_tracking_init(). */
    double sum_corr_e, sum_corr_l, sum_corr_p, sum_corr_noise;
    double tx_phase_ref_ts, tx_phase_ref;
    double last_code_off_samples;
    
    Complex_t prompt[E1B_PROMPT_RING];
    int prompt_count;
    int num_periods;
    double num_tx_codes;
    bool half_rate_checked;

    /* Tustin loop filter state (active when loop_filter == E1B_LOOP_FILTER_TUSTIN) */
    Loop2_State_t pll_tustin;   /**< Tustin PLL filter state */
    Loop2_State_t dll_tustin;   /**< Tustin DLL filter state */
    e1b_loop_filter_t loop_filter; /**< Loop filter type selection (default: CURRENT) */

} E1B_Tracking_t;


typedef struct {
    /* Identity / front-end */
    int prn;
    e1b_signal_e1b_t sig;
    double fc, fs, fi;
    bool invert_spectrum;
    e1b_modulation_t modulation;

    double code_sec;       /* 4e-3                                          */
    int code_len;          /* 8184 BOC sub-chips                            */
    int code_sp;           /* samples per code period = round(fs*code_sec)  */
    double tau_dll;

    e1b_state_t state;
    double ts_sec;

    /* Sub-system state */
    E1B_Acquisition_t acq;
    E1B_Tracking_t trk;

    /* Idle */
    int num_idl_periods;
    bool wants_acq;        /* idle backoff elapsed; waiting for a search slot */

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

    bool verbose;
} E1B_Channel_t;

/* Acquisition concurrency cap (allow all PRNs to search in parallel). */
#define E1B_MAX_CONCURRENT_ACQ 36





/* Initialize a channel for `prn` at the given front-end params. Returns 0/-1. */
int e1b_channel_init(E1B_Channel_t *ch, int prn, double fs, double fi,
                    bool invert_spectrum, bool verbose, int loop_filter);
/* Same as e1b_channel_init with an explicit E1-B modulation type. */
int e1b_channel_init_ex(E1B_Channel_t *ch, int prn, double fs, double fi,
                        bool invert_spectrum, bool verbose, int loop_filter,
                        e1b_modulation_t modulation);
/* Initialize a lightweight tracking+I/NAV channel without allocating the
 * 18.75 MiB per-channel 480-bin acquisition workspace (used by decoupled live
 * acquisition engines). Returns 0/-1. */
int e1b_channel_init_tracking_only(E1B_Channel_t *ch, int prn, double fs, double fi,
                                   bool invert_spectrum, bool verbose, int loop_filter);
int e1b_channel_init_tracking_only_ex(E1B_Channel_t *ch, int prn, double fs, double fi,
                                      bool invert_spectrum, bool verbose, int loop_filter,
                                      e1b_modulation_t modulation);
void e1b_channel_free(E1B_Channel_t *ch);

/* Process one 2-code-period window (2*code_sp samples) at stream time ts_sec. */
void e1b_channel_process(E1B_Channel_t *ch, const Complex_f_t *window, double ts_sec);

bool e1b_channel_is_tracking(const E1B_Channel_t *ch);
bool e1b_channel_is_acquiring(const E1B_Channel_t *ch);
bool e1b_channel_wants_acq(const E1B_Channel_t *ch);
void e1b_channel_admit_acquisition(E1B_Channel_t *ch);
bool e1b_channel_ephemeris_complete(const E1B_Channel_t *ch);
bool e1b_channel_is_healthy_for_pvt(const E1B_Channel_t *ch);

/* Transition to IDLE (called from tracking.c on signal loss). */
void e1b_channel_idle_start(E1B_Channel_t *ch);

/* Transition to TRACK after successful acquisition (called from acquisition.c). */
void e1b_channel_tracking_start(E1B_Channel_t *ch, double doppler_hz, double cn0,
                                double code_off_sec, int code_offset_idx);

/* GST transmit time (s of week) at the last snapshot, if anchored. */
bool sv_t_tx(const E1B_Channel_t *c, double *t_tx, uint32_t *week);

/* Coast channel carrier and code NCOs across dropped sample blocks */
void e1b_channel_coast(E1B_Channel_t *ch, uint64_t dropped_samples);

#endif /* E1B_CHANNEL_H */
