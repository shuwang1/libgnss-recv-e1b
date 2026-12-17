/*
 * e1b_live_engine.h — Zero-cache native gnss_rxcap_v1 Galileo E1B live engine.
 *
 * 3-stage decoupled architecture for 2.560 MS/s RTL-SDR / HackRF / FAKE streams:
 *   1. Native blocking HAL reader (20,480 complex pairs = 8 ms = 2 E1B periods,
 *      zero RF disk caching: record_stem_path = NULL, recorded_pairs == 0).
 *   2. Exact 2N=20,480 hop-N=10,240 sliding window with post-gap overlap
 *      re-priming (never splicing pre-gap and post-gap samples) driving up to
 *      16 lightweight tracking+I/NAV channels in parallel.
 *   3. Single detached background acquisition worker using exact 2N=20,480
 *      zero-padded shared-forward-FFT PCPS (125 Hz exact bins, M=1 forward FFT
 *      per period, ~7.7 MiB total vs 675 MiB legacy per-channel grids), local
 *      fine Doppler refinement, independent 2nd-dwell confirmation, and exact
 *      sample-referenced delta-N handoff.
 */
#ifndef E1B_LIVE_ENGINE_H
#define E1B_LIVE_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gnss_rxcap_v1.h"
#include "mixers.h"

#ifdef __cplusplus
extern "C" {
#endif

#define E1B_LIVE_MAX_PRNS      36
#define E1B_LIVE_MAX_CHANNELS  16

typedef struct {
    gnss_rxcap_v1_backend_t backend;
    const char *device;          /* e.g. "0" for RTL-SDR, NULL for HackRF */
    double center_hz;            /* 1575.42e6 */
    double sampling_freq;        /* 2.56e6 */
    uint32_t filter_bw_hz;       /* Optional HackRF analog baseband filter BW [Hz] (0 = default) */
    double rtlsdr_gain_db;       /* 49.6 (Phase 0.3 E1 bench-qualified) */
    int32_t hackrf_lna_db;
    int32_t hackrf_vga_db;
    bool hackrf_amp_enable;
    bool bias_tee_enable;        /* true for RTL-SDR unless --no-bias-tee */
    bool dc_block_enable;        /* true */
    int32_t ppm_correction;      /* 0 */

    double duration_s;           /* 0 = run until SIGINT/EOF */
    int prns[64];                /* empty (n_prns == 0) => PRNs 1..36 */
    int n_prns;
    int max_channels;            /* default 16 */

    /* Detached 2N=20,480 acquisition worker settings */
    int acq_periods;             /* noncoherent 4 ms periods (default 4 => 20 ms 5-period snap) */
    double acq_doppler_max_hz;   /* default 12000.0 */
    double acq_doppler_step_hz;  /* default 125.0 (Fs / 20480 exact M=1) */
    double acq_cn0_thresh_db;    /* default 35.0 */
    double acq_pspr_thresh;      /* default 2.0 */
    int acq_period_ms;           /* default 1500 ms between sweeps */
    int acq_threads;             /* default 4 */
    bool require_confirm;        /* default true: 2nd independent dwell confirm */
    double max_handoff_age_s;    /* default 0.50 s */

    /* Tracking & PVT settings */
    bool invert_spectrum;        /* default false */
    int loop_filter;             /* 0 = C default K&H PLL + PI rate-trim DLL */
    bool enable_alt;             /* default false in autonomous live mode */
    double target_alt;           /* only used when enable_alt == true */
    bool enable_raim;            /* default true */
    bool enable_tropo;           /* default true */
    bool enable_iono;            /* default true */
    bool enable_hatch;           /* default true */
    double max_coast_s;          /* max gap holdover for NCO coasting (default 0.25 s) */

    /* External-only truth scoring (NEVER seeds PVT solver anchor/alt) */
    bool has_truth;
    double truth_lat_deg;
    double truth_lon_deg;
    double truth_alt_m;
    double max_pos_error_m;

    /* Output receipts */
    const char *json_out_path;   /* JSON summary receipt path ("-" = stdout) */
    const char *jsonl_out_path;  /* Optional legacy per-epoch JSONL stream */
    const char *s3_jsonl_out_path; /* Optional S3 off-thread provenance JSONL stream (--s3-jsonl) */
    const char *session_id;      /* Optional session tag */
    bool verbose;

    /* Optional externally-opened handle (for BACKEND_FAKE deterministic tests).
     * When non-NULL, e1b_live_run() reads from this handle without calling
     * open() or close() on it. */
    gnss_rxcap_v1_t *external_rxcap;
} e1b_live_opts_t;

typedef struct {
    int prn;
    bool acquired;
    double doppler_hz;
    double code_offset_samples;
    double cn0_dbhz;
    double pspr;
    double pnr;
} e1b_live_acq_hit_t;

typedef struct {
    gnss_rxcap_v1_info_t rx_info;
    gnss_rxcap_v1_stats_t rx_stats;

    uint64_t total_blocks_read;
    uint64_t total_pairs_read;
    uint64_t total_periods_processed;
    uint64_t trailing_fragment_pairs;
    uint64_t exact_gap_events;
    uint64_t exact_gap_pairs;
    uint64_t unknown_break_events;
    uint64_t downstream_skipped_pairs;

    uint64_t acq_sweeps_run;
    uint64_t acq_candidates_found;
    uint64_t acq_confirmed_handoffs;
    uint64_t acq_stale_rejected;

    double wall_elapsed_s;
    double stream_elapsed_s;
    double block_service_p50_ms;
    double block_service_p95_ms;
    double block_service_p99_ms;
    double block_service_max_ms;
    double queued_age_p99_ms;
    double queued_age_max_ms;
    uint64_t deadline_misses_8ms;
    double last_acq_sweep_ms;
    double max_acq_sweep_ms;
    double max_handoff_age_ms;
    double peak_rss_mib;

    int svs_acquired;
    int svs_tracked_final;
    int svs_with_words;
    int svs_with_eph;
    uint64_t total_words_ok;
    uint64_t total_crc_attempts;
    uint64_t total_crc_ok;
    uint64_t total_crc_fail;

    double ttfl_s;
    double first_word_s;
    double first_eph_s;
    double first_fix_s;

    int pvt_epochs_attempted;
    int pvt_fixes_valid;
    int pvt_fixes_autonomous;
    int max_consec_autonomous;
    double last_lat_deg;
    double last_lon_deg;
    double last_alt_m;
    double last_pdop;

    bool truth_evaluated;
    double mean_2d_err_m;
    double median_2d_err_m;
    double p95_2d_err_m;
    double mean_3d_err_m;
    double p95_3d_err_m;
    bool truth_pass;

    bool s3_receipt_complete;
    int terminal_rc;
} e1b_live_summary_t;

/* Populate recommended defaults for the given backend (2.56 MS/s, 1575.42 MHz,
 * 49.6 dB gain, Bias-T ON for RTL-SDR, 2N=20,480 M=1 batch acq, autonomous PVT). */
void e1b_live_opts_default(e1b_live_opts_t *opts, gnss_rxcap_v1_backend_t backend);

/* Run the zero-cache live E1B engine to completion (EOF, duration_s, or SIGINT).
 * Returns 0 on clean completion, non-zero on open/read/device/config failure. */
int e1b_live_run(const e1b_live_opts_t *opts, e1b_live_summary_t *out_summary);

/* Standalone 2N=20,480 zero-padded shared-forward-FFT PCPS batch search helper
 * (exposed for unit testing bit-exact peak parity against acquisition_proc()).
 * `samples` must contain at least (num_periods + 1) * code_sp complex samples. */
int e1b_live_batch_acq_search(
    const Complex_float_t *samples,
    size_t num_samples,
    double fs,
    const int *prns,
    int n_prns,
    int num_periods,
    double center_doppler_hz,
    double doppler_max_hz,
    double doppler_step_hz,
    double cn0_thresh_db,
    double pspr_thresh,
    int num_threads,
    e1b_live_acq_hit_t *out_hits);

#ifdef __cplusplus
}
#endif

#endif /* E1B_LIVE_ENGINE_H */
