#include "receiver.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#include "pvt_solver.h"
#include "output.h"
#include "satellite_pvt.h"
#include "pvt_engine.h"
#include "e1b_pvt_fallback.h"
#include "carrier_noise.h"
#include "signal.h"
#include "range.h"
#include "coordinates.h"
#include "date_time.h"
#include "ephemeris.h"
#include "ionospheric_delays.h"
#include "logger.h"
#include "gnss_rt_ring.h"
#include "gnss_recv_json.h"
#ifdef _OPENMP
#include <omp.h>
#endif

/* === sample-rate conformance for the I/NAV decode layer ===
 * Rates verified end-to-end (including 2.560 MS/s RTL-SDR live/synthetic I/NAV
 * with soft-LLR Viterbi and CRC-24Q). Acquisition and tracking work at every
 * rate below; rates not listed in fs_decode_validated emit a warning. */
static const double fs_decode_validated[] = { 2560000.0, 4092000.0, 5115000.0, 6138000.0, 8192000.0 };
static const double fs_decode_partial[]   = { 2046000.0 };
static const double fs_decode_failed[]    = { 3069000.0, 3200000.0 };

/* 10 Hz tolerance: the CLI parses "4.092M" to 4091999.999... in double, and the
 * nearest two entries in these tables are 477 kHz apart, so this cannot
 * mis-classify a listed rate or swallow an unlisted one. */
static bool fs_in_table(double fs, const double *tab, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (fabs(fs - tab[i]) <= 10.0) return true;
    return false;
}

static e1b_fs_decode_status_t e1b_fs_decode_status(double fs)
{
    if (fs_in_table(fs, fs_decode_validated,
                    sizeof fs_decode_validated / sizeof fs_decode_validated[0]))
        return E1B_FS_DECODE_VALIDATED;
    if (fs_in_table(fs, fs_decode_partial,
                    sizeof fs_decode_partial / sizeof fs_decode_partial[0]))
        return E1B_FS_DECODE_PARTIAL;
    if (fs_in_table(fs, fs_decode_failed,
                    sizeof fs_decode_failed / sizeof fs_decode_failed[0]))
        return E1B_FS_DECODE_FAILED;
    return E1B_FS_DECODE_UNMEASURED;
}

static bool e1b_effective_flag(bool set, bool enabled)
{
    return set ? enabled : true;
}

/* CBOC code tracking at 4.092 MS/s walks the frozen correlator across its
 * quantized sample-grid cells, leaving a slowly drifting code bias that a
 * short Hatch window follows too closely. A code-carrier blend tracks the
 * carrier-derived range while damping the cell chatter; the weight starts at
 * 1/k so the first epoch's grid-cell quantization bias is averaged out over
 * the acquisition transient instead of being carried at a 67 s time constant,
 * then floors at 0.015 to keep damping long-term chatter. The innovation clamp
 * keeps isolated discriminator spikes from firing into the smoothed range. The
 * Hatch bank still runs alongside as the slip detector and variance source,
 * and high-C/N0 observations use its smoothed range directly so a noiseless
 * capture keeps the frozen Hatch accuracy. */
#define CBOC_SMOOTH_ALPHA      0.015
#define CBOC_SMOOTH_CLAMP_M    2.0
#define CBOC_SMOOTH_MAX_FS     5000000.0
#define CBOC_SMOOTH_MAX_CN0    46.0

typedef struct {
    uint32_t prn;
    bool initialized;
    double wavelength_m;
    double last_phase_cycles;
    double last_time_s;
    double smoothed_pr;
    uint32_t epochs;
} e1b_cboc_smoother_t;

static double e1b_cboc_smooth_update(e1b_cboc_smoother_t *states, int *count,
                                     uint32_t prn, double raw_pr,
                                     double phase_cycles, double time_s,
                                     double wavelength_m, bool reset)
{
    if (!isfinite(raw_pr) || !isfinite(phase_cycles) || !isfinite(time_s) ||
        !(wavelength_m > 0.0))
        return raw_pr;

    e1b_cboc_smoother_t *st = NULL;
    for (int i = 0; i < *count; i++) {
        if (states[i].prn == prn) { st = &states[i]; break; }
    }
    if (!st) {
        if (*count >= MAX_SATS) return raw_pr;
        st = &states[(*count)++];
        memset(st, 0, sizeof(*st));
        st->prn = prn;
        st->wavelength_m = wavelength_m;
    }

    double dt = time_s - st->last_time_s;
    if (reset || !st->initialized || dt < 0.0 || dt > 10.0 ||
        fabs(st->wavelength_m - wavelength_m) > 1e-9) {
        st->initialized = true;
        st->wavelength_m = wavelength_m;
        st->last_phase_cycles = phase_cycles;
        st->last_time_s = time_s;
        st->smoothed_pr = raw_pr;
        st->epochs = 1;
        return raw_pr;
    }

    double projected = st->smoothed_pr +
                       (phase_cycles - st->last_phase_cycles) * wavelength_m;
    double innovation = raw_pr - projected;
    if (!isfinite(projected) || !isfinite(innovation)) {
        st->last_phase_cycles = phase_cycles;
        st->last_time_s = time_s;
        st->smoothed_pr = raw_pr;
        st->epochs = 1;
        return raw_pr;
    }
    if (innovation > CBOC_SMOOTH_CLAMP_M) innovation = CBOC_SMOOTH_CLAMP_M;
    else if (innovation < -CBOC_SMOOTH_CLAMP_M) innovation = -CBOC_SMOOTH_CLAMP_M;
    st->epochs++;
    double alpha = 1.0 / (double)st->epochs;
    if (alpha < CBOC_SMOOTH_ALPHA) alpha = CBOC_SMOOTH_ALPHA;
    st->smoothed_pr = projected + alpha * innovation;
    st->last_phase_cycles = phase_cycles;
    st->last_time_s = time_s;
    return st->smoothed_pr;
}

int e1b_receiver_init(e1b_receiver_t *rx, const e1b_receiver_config_t *cfg)
{
    if (!rx || !cfg) return -1;
    memset(rx, 0, sizeof(*rx));
    rx->cfg = *cfg;
    bool eff_tropo = e1b_effective_flag(cfg->tropo_set, cfg->tropo_enabled);
    bool eff_iono = e1b_effective_flag(cfg->iono_set, cfg->iono_enabled);

    rx->saved_disable_atmos = pvt_solver_get_disable_atmos();
    rx->saved_enable_tropo = pvt_solver_get_enable_tropo();
    rx->saved_enable_iono = pvt_solver_get_enable_iono();
    rx->saved_enable_tgd = pvt_solver_get_enable_tgd();
    rx->solver_globals_saved = true;

    /* Enable the shared solver TGD path once at init. Galileo OS SIS ICD v2.1
     * §5.1.5 requires single-frequency E1-B I/NAV to subtract BGD(E1,E5b) =
     * eph.tgd[1] (already applied by predict_galileo_satellite_position() in
     * satpos.clock_corr, so obs.sv_tgd = 0.0 avoids double subtraction). */
    pvt_solver_set_disable_atmos(false);
    pvt_solver_set_enable_tgd(true);
    /* Match the generator's NeQuick-G + simplified Saastamoinen ensemble and
     * the live engine; file-replay PVT otherwise leaves up to ~5 m of
     * elevation-dependent tropospheric bias that trips RAIM at low elevation. */
    pvt_solver_set_enable_tropo(eff_tropo);
    pvt_solver_set_enable_iono(eff_iono);
    if (e1b_recording_open(&rx->rec, cfg->path, cfg->fmt, cfg->fs) != 0)
        goto fail;

    rx->code_sp = (int)llround(cfg->fs * E1B_E1_CODE_PERIOD);

    /* Warn rather than refuse: acquisition and tracking are validated at every
     * rate in these tables, and the almanac PVT path does not consume I/NAV, so a
     * 2.560 MS/s RTL-SDR capture is still useful. Straight to stderr because
     * main-cli silences the logger unless -v is given. */
    rx->fs_decode_status = e1b_fs_decode_status(cfg->fs);
    if (rx->fs_decode_status != E1B_FS_DECODE_VALIDATED) {
        const char *why =
            rx->fs_decode_status == E1B_FS_DECODE_FAILED  ? "is measured NOT to decode I/NAV" :
            rx->fs_decode_status == E1B_FS_DECODE_PARTIAL ? "decodes I/NAV only partially (measured)" :
                                                            "has no I/NAV decode measurement";
        fprintf(stderr,
                "WARNING: fs=%.0f Hz %s. Acquisition and tracking still work and the "
                "almanac PVT path is unaffected, but decoded ephemerides should be "
                "expected to be absent. Decode-validated rates: 2.560, 4.092, 5.115, 6.138, 8.192 MS/s.\n",
                cfg->fs, why);
    }

    rx->n_chans = cfg->n_prns;
    rx->chans = (E1B_Channel_t *)calloc((size_t)rx->n_chans, sizeof(E1B_Channel_t));
    if (!rx->chans) goto fail;
    for (int i = 0; i < rx->n_chans; i++) {
        if (e1b_channel_init_ex(&rx->chans[i], cfg->prns[i], cfg->fs, cfg->fi,
                                cfg->invert_spectrum, cfg->verbose, cfg->loop_filter,
                                cfg->modulation) != 0)
            goto fail;
    }
    rx->window = (Complex_f_t *)malloc((size_t)2 * rx->code_sp * sizeof(Complex_f_t));
    if (!rx->window) goto fail;
    rx->off_samples = (long)llround(cfg->skip_sec * cfg->fs);
    /* align the start offset to a code period so the window cadence is clean */
    rx->off_samples -= rx->off_samples % rx->code_sp;
    if (rx->off_samples < 0) rx->off_samples = 0;

    if (cfg->almanac_path || cfg->download_almanac) {
        e1b_pvt_engine_t *pvt = (e1b_pvt_engine_t *)calloc(1, sizeof(e1b_pvt_engine_t));
        if (pvt) {
            e1b_pvt_engine_init(pvt);
            if (cfg->almanac_path) {
                e1b_pvt_engine_load_almanac(pvt, cfg->almanac_path);
            }
            if (cfg->download_almanac) {
                e1b_pvt_engine_download_almanac(pvt);
            }
            if (cfg->enable_alt) {
                e1b_pvt_engine_set_alt_constraint(pvt, true, cfg->target_alt);
            }
            rx->pvt_engine = pvt;
        }
    }

    rx->s3_receipt_complete = true;
    if (cfg->s3_jsonl_path && cfg->s3_jsonl_path[0] != '\0') {
        rx->s3_exporter = gnss_recv_json_v2_create(cfg->s3_jsonl_path, 512);
        if (!rx->s3_exporter) {
            rx->s3_receipt_complete = false;
            goto fail;
        }
        gnss_recv_json_v2_set_run_id(rx->s3_exporter,
            (cfg->mode == GNSS_RECV_MODE_REALTIME) ? "e1b-file-realtime" : "e1b-file-replay");
    }

    return 0;

fail:
    e1b_receiver_free(rx);
    return -1;
}

void e1b_receiver_free(e1b_receiver_t *rx)
{
    if (!rx) return;
    if (rx->s3_exporter) {
        gnss_recv_json_v2_stats_t s3_st;
        memset(&s3_st, 0, sizeof(s3_st));
        if (gnss_recv_json_v2_close(rx->s3_exporter, &s3_st) != 0 || !s3_st.receipt_complete) {
            rx->s3_receipt_complete = false;
        }
        rx->s3_exporter = NULL;
    }
    if (rx->pvt_engine) {
        free(rx->pvt_engine);
        rx->pvt_engine = NULL;
    }
    if (rx->chans) {
        for (int i = 0; i < rx->n_chans; i++)
            e1b_channel_free(&rx->chans[i]);
        free(rx->chans);
    }
    free(rx->window);
    e1b_recording_close(&rx->rec);
    if (rx->solver_globals_saved) {
        /* RFC-2026-UTIL-01 permanently latches manual iono control once
         * set_enable_iono() has been called; restore observable getters here
         * without touching the frozen submodule API. */
        pvt_solver_set_disable_atmos(rx->saved_disable_atmos);
        pvt_solver_set_enable_tropo(rx->saved_enable_tropo);
        pvt_solver_set_enable_iono(rx->saved_enable_iono);
        pvt_solver_set_enable_tgd(rx->saved_enable_tgd);
        rx->solver_globals_saved = false;
    }
}

static bool all_eph_complete(const e1b_receiver_t *rx)
{
    for (int i = 0; i < rx->n_chans; i++)
        if (!e1b_channel_ephemeris_complete(&rx->chans[i]))
            return false;
    return rx->n_chans > 0;
}

/* Admit idle channels wanting to search, up to the concurrency cap. */
static void admit_acquisitions(e1b_receiver_t *rx)
{
    int acquiring = 0;
    for (int i = 0; i < rx->n_chans; i++)
        if (e1b_channel_is_acquiring(&rx->chans[i])) acquiring++;
    for (int i = 0; i < rx->n_chans && acquiring < E1B_MAX_CONCURRENT_ACQ; i++) {
        if (e1b_channel_wants_acq(&rx->chans[i])) {
            e1b_channel_admit_acquisition(&rx->chans[i]);
            acquiring++;
        }
    }
}

/* GST transmit time (normalized week + seconds of week in [0, 604800)) at the
 * last snapshot, if anchored. */
bool sv_t_tx(const E1B_Channel_t *c, double *t_tx, uint32_t *week)
{
    if (!c || !c->nav.has_anchor || !t_tx || !week) return false;
    double tow = c->nav.anchor_tow_sec + (c->meas.trk_phase - c->nav.anchor_trk_phase)
               - c->meas.code_off_sec;
    uint32_t wk = c->nav.anchor_week;
    while (tow >= 604800.0) {
        tow -= 604800.0;
        wk++;
    }
    while (tow < 0.0 && wk > 0) {
        tow += 604800.0;
        wk--;
    }
    *t_tx = tow;
    *week = wk;
    return true;
}

#define E1B_RING_CAPACITY 512

typedef struct {
    e1b_recording_t *rec;
    long off_samples;
    int samples_per_block;
    gnss_rt_ring_t *ring;
    atomic_bool *stop;
} e1b_producer_args_t;

static void *e1b_realtime_producer_thread(void *arg)
{
    e1b_producer_args_t *pargs = (e1b_producer_args_t *)arg;
    e1b_recording_t *rec = pargs->rec;
    gnss_rt_ring_t *ring = pargs->ring;
    int n = pargs->samples_per_block;
    uint64_t block_idx = 0;
    long off = pargs->off_samples;
    Complex_f_t *temp_buf = (Complex_f_t *)malloc((size_t)n * sizeof(Complex_f_t));
    if (!temp_buf) {
        gnss_rt_ring_close(ring);
        return NULL;
    }

    for (;;) {
        if (atomic_load_explicit(pargs->stop, memory_order_acquire)) break;

        /* File replay is lossless: wait for consumer space rather than evicting
         * unread blocks when a slow processing period exceeds the pacing bound. */
        if (ring->overflow_policy != GNSS_OVERFLOW_BLOCK) {
            while (gnss_rt_ring_occupancy(ring, NULL) + 16 >= ring->capacity) {
                usleep(200);
                if (atomic_load_explicit(pargs->stop, memory_order_acquire)) break;
            }
            if (atomic_load_explicit(pargs->stop, memory_order_acquire)) break;
        }

        if (e1b_recording_read(rec, off, (size_t)n, temp_buf) != 0) {
            break;
        }
        uint64_t soff = (uint64_t)off;
        off += n;

        if (gnss_rt_ring_push(ring, temp_buf, (size_t)n, block_idx++, soff) < 0) {
            break;
        }
    }

    free(temp_buf);
    gnss_rt_ring_close(ring);
    return NULL;
}

static bool e1b_file_exact_iono_delays(const pvt_obs_t *obs, int num_obs,
                                       const double seed_xyz[3],
                                       const Ionoutc_t *ion, galtime_t g,
                                       double delays_out[MAX_SATS])
{
    if (!obs || num_obs <= 0 || num_obs > MAX_SATS || !seed_xyz || !ion || !delays_out)
        return false;
    if (!isfinite(seed_xyz[0]) || !isfinite(seed_xyz[1]) || !isfinite(seed_xyz[2]))
        return false;
    double rx_llh[3];
    xyz2llh(rx_llh, seed_xyz);
    double t[3][3];
    ltcmat(t, rx_llh);
    for (int i = 0; i < num_obs; i++) {
        double sat_xyz[3] = { obs[i].sv_x, obs[i].sv_y, obs[i].sv_z };
        if (!isfinite(sat_xyz[0]) || !isfinite(sat_xyz[1]) || !isfinite(sat_xyz[2]))
            return false;
        double sat_llh[3];
        xyz2llh(sat_llh, sat_xyz);
        double rel[3] = {
            sat_xyz[0] - seed_xyz[0],
            sat_xyz[1] - seed_xyz[1],
            sat_xyz[2] - seed_xyz[2]
        };
        double neu[3], azel[2];
        ecef2neu(neu, rel, &t[0][0]);
        neu2azel(azel, neu);
        double delay = calc_galileo_nequick_delay(ion, g, rx_llh, sat_llh,
                                                  azel, 1575.42e6);
        if (!isfinite(delay)) return false;
        delays_out[i] = delay;
    }
    return true;
}

void e1b_receiver_run(e1b_receiver_t *rx)
{
    int n = rx->code_sp;
    /* Prime: read the first code period into the first half of the window. */
    if (e1b_recording_read(&rx->rec, rx->off_samples, (size_t)n, rx->window) != 0)
        return;
    rx->off_samples += n;

    bool realtime_active = (rx->cfg.mode == GNSS_RECV_MODE_REALTIME);
    gnss_rt_ring_t ring;
    atomic_bool ring_stop = ATOMIC_VAR_INIT(false);
    e1b_producer_args_t pargs;
    pthread_t prod_thread;

    if (realtime_active) {
        if (gnss_rt_ring_init(&ring, E1B_RING_CAPACITY, (size_t)n, sizeof(Complex_f_t),
                              rx->cfg.overflow_policy) != 0) {
            return;
        }
        pargs.rec = &rx->rec;
        pargs.off_samples = rx->off_samples;
        pargs.samples_per_block = n;
        pargs.ring = &ring;
        pargs.stop = &ring_stop;
        if (pthread_create(&prod_thread, NULL, e1b_realtime_producer_thread, &pargs) != 0) {
            gnss_rt_ring_free(&ring);
            return;
        }
    }

    gnss_hatch_bank_t eph_hatch_bank;
    gnss_hatch_bank_init(&eph_hatch_bank, 25, 2.5);
    e1b_cboc_smoother_t cboc_smoothers[MAX_SATS];
    int n_cboc_smoothers = 0;
    bool rx_clock_anchored = false;
    double rx_clock_offset_s = 0.0;
    bool have_last_sol_xyz = false;
    double last_sol_xyz[3] = { 0.0, 0.0, 0.0 };
    const bool eff_tropo = e1b_effective_flag(rx->cfg.tropo_set, rx->cfg.tropo_enabled);
    const bool eff_iono = e1b_effective_flag(rx->cfg.iono_set, rx->cfg.iono_enabled);
    const bool eff_raim = e1b_effective_flag(rx->cfg.raim_set, rx->cfg.raim_enabled);
    const bool eff_hatch = e1b_effective_flag(rx->cfg.hatch_set, rx->cfg.hatch_enabled);
    const bool use_cboc_smoother =
        eff_hatch && rx->cfg.modulation == E1B_MOD_CBOC &&
        rx->cfg.fs <= CBOC_SMOOTH_MAX_FS;

    gnss_rtk_ctx_t *rtk_ctx = rx->cfg.has_rtk_bridge ? gnss_rtk_create(&rx->cfg.rtk_cfg) : NULL;
    int32_t eph_pushed_iode[64];
    double  eph_pushed_toe[64];
    for (int i = 0; i < 64; i++) { eph_pushed_iode[i] = -1; eph_pushed_toe[i] = -1.0; }

    /* Uncapped running truth error stats (independent of E1B_MAX_JSON_FIXES) */
    bool have_truth_xyz = false;
    double truth_xyz_run[3] = {0.0, 0.0, 0.0};
    double truth_err_sum_all = 0.0;
    uint64_t truth_err_cnt_all = 0;
    if (rx->cfg.truth && rx->cfg.truth[0] != '\0') {
        double tlat = 0, tlon = 0, talt = 0;
        if (gnss_cli_parse_lla(rx->cfg.truth, &tlat, &tlon, &talt) == 0) {
            double tlla[3] = { tlat * (M_PI / 180.0), tlon * (M_PI / 180.0), talt };
            llh2xyz(truth_xyz_run, tlla);
            have_truth_xyz = true;
        }
    }

    uint64_t total_periods = 1;
    uint64_t last_pvt_sec = 0;
    bool ever_aided_state = false;
    unsigned cold_start_deferrals = 0;
    for (;;) {
        if (realtime_active) {
            size_t popped_n = 0;
            uint64_t blk_idx = 0, soff = 0, overrun_samples = 0;
            int prc = gnss_rt_ring_pop_ex(&ring, rx->window + n, &popped_n,
                                          &blk_idx, &soff, &overrun_samples);
            if (prc != 0) break;
            if (overrun_samples > 0) {
                /* P0 continuity fix: never splice pre-gap [P1] and post-gap [P3]
                 * into a single 2N window. Advance clock by exact gap, coast
                 * tracked channels (which invalidates partial I/NAV), reset
                 * Hatch smoothers, and re-prime rx->window[0..n-1] strictly
                 * from this post-gap period before fetching the next period. */
                for (int i = 0; i < rx->n_chans; i++) {
                    e1b_channel_coast(&rx->chans[i], overrun_samples);
                }
                gnss_hatch_bank_reset(&eph_hatch_bank);
                n_cboc_smoothers = 0;
                have_last_sol_xyz = false;
                uint64_t skipped_periods = (overrun_samples + (uint64_t)n / 2u) / (uint64_t)n;
                total_periods += skipped_periods + 1u;
                memcpy(rx->window, rx->window + n, (size_t)n * sizeof(Complex_f_t));
                continue;
            }
        } else {
            /* Read the current code period into the second half of the window. */
            if (e1b_recording_read(&rx->rec, rx->off_samples, (size_t)n,
                                  rx->window + n) != 0)
                break;
            rx->off_samples += n;
        }
        double ts = (double)total_periods * E1B_E1_CODE_PERIOD;
        rx->data_sec = ts;
        rx->total_periods = total_periods;

        admit_acquisitions(rx);
        logger_set_sim_time(ts);
#ifdef _OPENMP
        #pragma omp parallel for schedule(dynamic, 1) if(rx->n_chans > 1)
#endif
        for (int i = 0; i < rx->n_chans; i++)
            e1b_channel_process(&rx->chans[i], rx->window, ts);

        if (rx->cfg.max_sec > 0.0 && ts >= rx->cfg.max_sec)
            break;
        if (rx->cfg.exit_on_eph && all_eph_complete(rx))
            break;

        /* Run Almanac-based PVT solver at 5 Hz (every 50 periods = 200 ms) */
        if (rx->pvt_engine && (total_periods % (uint64_t)llround(0.2 / E1B_E1_CODE_PERIOD) == 0)) {
            e1b_pvt_engine_t *pvt = (e1b_pvt_engine_t *)rx->pvt_engine;
            e1b_pvt_fix_t fix;
            e1b_pvt_engine_solve_epoch(pvt, rx, &fix);
        }

        /* Run 1 Hz ephemeris-based PVT solver */
        uint64_t cur_sec = (uint64_t)floor(ts + 1e-9);
        if (cur_sec > last_pvt_sec) {
            last_pvt_sec = cur_sec;
            pvt_obs_t obs[MAX_SATS];
            memset(obs, 0, sizeof(obs));
            int num_obs = 0;
            double tow_ref = 0.0;
            bool nequick_found = false;
            double nequick_ai[4] = { 0.0, 0.0, 0.0, 0.0 };
            int nequick_month = 1;
            double nequick_tow = 0.0;
            uint32_t nequick_week = 0;
            /* F12: GST week anchored from decoded I/NAV WN (word 5) — never
             * hardcode a week number. Captured below from sv_t_tx(). */
            uint32_t gst_week_anchor = 0;
            for (int i = 0; i < rx->n_chans; i++) {
                const E1B_Channel_t *c = &rx->chans[i];
                if (!e1b_channel_is_tracking(c) || !e1b_channel_is_healthy_for_pvt(c)) continue;
                double t_tx = 0.0; uint32_t week = 0;
                if (!sv_t_tx(c, &t_tx, &week)) continue;
                if (!e1b_ephemeris_age_acceptable(&c->nav.eph, week, t_tx)) continue;
                if (gst_week_anchor == 0 && week != 0) gst_week_anchor = week;
                if (!nequick_found && c->nav.eph.gal_iono_valid) {
                    double ai[3] = { c->nav.eph.ai0, c->nav.eph.ai1, c->nav.eph.ai2 };
                    if (ai[0] != 0.0 || ai[1] != 0.0 || ai[2] != 0.0) {
                        int mon = 1;
                        if (week != 0u) {
                            time_t unix_t = (time_t)(935280000.0 + (double)week * 604800.0 + t_tx - 18.0);
                            struct tm tm_utc;
                            if (gmtime_r(&unix_t, &tm_utc) != NULL && tm_utc.tm_mon >= 0 && tm_utc.tm_mon <= 11) {
                                mon = tm_utc.tm_mon + 1;
                            }
                        }
                        nequick_ai[0] = ai[0];
                        nequick_ai[1] = ai[1];
                        nequick_ai[2] = ai[2];
                        nequick_ai[3] = (double)c->nav.eph.iono_storm;
                        nequick_month = mon;
                        nequick_tow = t_tx;
                        nequick_week = week;
                        nequick_found = true;
                    }
                }
                if (num_obs == 0 || t_tx > tow_ref) tow_ref = t_tx;
                num_obs++;
            }
            if (num_obs >= 4) {
                static const double GALILEO_MEO_MEAN_PROPAGATION_DELAY_S = 0.079;
                /* Anchor local receiver clock once and advance monotonically by ts
                 * so pseudorange deltas match carrier_phase_cycles (+delta_rho_i)
                 * without closest-SV Doppler contamination in the Hatch filter. */
                if (!rx_clock_anchored ||
                    fabs((rx_clock_offset_s + ts) - (tow_ref + GALILEO_MEO_MEAN_PROPAGATION_DELAY_S)) > 0.5) {
                    rx_clock_offset_s = (tow_ref + GALILEO_MEO_MEAN_PROPAGATION_DELAY_S) - ts;
                    rx_clock_anchored = true;
                }
                double t_rx = rx_clock_offset_s + ts;
                int obs_ch_idx[MAX_SATS];
                double obs_cn0[MAX_SATS];
                num_obs = 0;
                for (int i = 0; i < rx->n_chans && num_obs < MAX_SATS; i++) {
                    const E1B_Channel_t *c = &rx->chans[i];
                    if (!e1b_channel_is_tracking(c) || !e1b_channel_is_healthy_for_pvt(c)) continue;
                    double t_tx = 0.0; uint32_t week = 0;
                    if (!sv_t_tx(c, &t_tx, &week)) continue;
                    if (!e1b_ephemeris_age_acceptable(&c->nav.eph, week, t_tx)) continue;

                    gal_satpos_t satpos;
                    if (predict_galileo_satellite_position(t_tx, c->prn, &c->nav.eph, &satpos) != 0) continue;

                    double cn0 = fmin(60.0, fmax(10.0, c->meas.cn0));
                    obs[num_obs].pr = (t_rx - t_tx) * 299792458.0;
                    obs[num_obs].sv_x = satpos.X;
                    obs[num_obs].sv_y = satpos.Y;
                    obs[num_obs].sv_z = satpos.Z;
                    obs[num_obs].sv_dt = satpos.clock_corr;
                    /* Galileo OS SIS ICD v2.1 Section 5.1.5: single-frequency E1-B
                     * I/NAV uses BGD(E1,E5b) = eph.tgd[1] (BGD(E1,E5a) = tgd[0] is
                     * for F/NAV E5a only). predict_galileo_satellite_position()
                     * already subtracts tgd[1] in satpos.clock_corr. */
                    obs[num_obs].sv_tgd = 0.0;
                    /* The Hatch filter propagates smoothed variance from the
                     * raw-code variance, but the nominal C/N0 mapping is
                     * optimistic for 4 ms E1-B tracking: uncalibrated weights
                     * leave WSSE ~27 over 4 dof and make RAIM FDE reject
                     * healthy satellites. Use 2x sigma. */
                    obs[num_obs].var = 4.0 * pow(10.0, -(cn0 - 45.0) / 10.0);
                    obs[num_obs].is_galileo = true;
                    obs[num_obs].sys = GNSS_SYS_GAL;
                    obs[num_obs].prn = (uint32_t)c->prn;
                    obs[num_obs].carrier_phase_cycles = -c->meas.carrier_cyc;
                    obs[num_obs].doppler_hz = c->meas.doppler_hz;
                    obs[num_obs].wavelength_m = 299792458.0 / 1575.42e6;
                    obs[num_obs].obs_time_s = t_rx;
                    obs[num_obs].has_carrier_phase = true;
                    obs[num_obs].has_doppler = isfinite(c->meas.doppler_hz);
                    /* Q11 (BUG-UTIL-004 follow-up): preset per-satellite Hatch
                     * carrier noise from tracking C/N0. Locked PLL B_n=5 Hz
                     * (B_PLL_NARROW), T_coh = E1B code period (4 ms). When
                     * C/N0 is out of range the bank default (3 mm) stays. */
                    if (eff_hatch) {
                        double sigma_c = e1b_carrier_std_from_cn0(
                            c->meas.cn0, 5.0, E1B_E1_CODE_PERIOD,
                            obs[num_obs].wavelength_m);
                        if (sigma_c > 0.0) {
                            gnss_hatch_filter_t *hf = gnss_hatch_bank_get(
                                &eph_hatch_bank, obs[num_obs].prn,
                                obs[num_obs].wavelength_m);
                            if (hf) gnss_hatch_filter_set_carrier_std(hf, sigma_c);
                        }
                    }
                    obs_ch_idx[num_obs] = i;
                    obs_cn0[num_obs] = cn0;
                    num_obs++;
                }

                if (num_obs >= 4) {
                    if (rtk_ctx) {
                        gnss_sdr_obs_t sdr_obs[MAX_SATS];
                        int n_sdr = 0;
                        for (int i = 0; i < rx->n_chans && n_sdr < MAX_SATS; i++) {
                            const E1B_Channel_t *c = &rx->chans[i];
                            if (!e1b_channel_is_tracking(c) || !e1b_channel_is_healthy_for_pvt(c)) continue;
                            double t_tx = 0.0; uint32_t week = 0;
                            if (!sv_t_tx(c, &t_tx, &week)) continue;
                            if (!e1b_ephemeris_age_acceptable(&c->nav.eph, week, t_tx)) continue;
                            if (c->prn >= 1 && c->prn < 64 &&
                                (eph_pushed_iode[c->prn] != (int32_t)c->nav.eph.iode ||
                                 fabs(eph_pushed_toe[c->prn] - c->nav.eph.toe.sec) > 0.5)) {
                                gnss_rtk_push_ephemeris(rtk_ctx, GNSS_RTK_SYS_GAL, c->prn, &c->nav.eph);
                                eph_pushed_iode[c->prn] = (int32_t)c->nav.eph.iode;
                                eph_pushed_toe[c->prn] = c->nav.eph.toe.sec;
                            }
                            memset(&sdr_obs[n_sdr], 0, sizeof(gnss_sdr_obs_t));
                            sdr_obs[n_sdr].sys = GNSS_RTK_SYS_GAL;
                            sdr_obs[n_sdr].prn = c->prn;
                            sdr_obs[n_sdr].obs_code = GNSS_RTK_CODE_L1B;
                            sdr_obs[n_sdr].tow_sec = t_rx;
                            /* Convert GST week (0..4095) to GPS week (+1024); never fabricate week 2200. */
                            sdr_obs[n_sdr].week = (week > 0) ? (int32_t)(week + 1024u) : 0;
                            sdr_obs[n_sdr].P_m = (t_rx - t_tx) * 299792458.0;
                            sdr_obs[n_sdr].L_cycles = -c->meas.carrier_cyc;
                            sdr_obs[n_sdr].D_hz = (float)c->meas.doppler_hz;
                            sdr_obs[n_sdr].cn0_dbhz = (float)c->meas.cn0;
                            n_sdr++;
                        }
                        gnss_rtk_sol_t rtk_sol;
                        gnss_rtk_process_epoch(rtk_ctx, sdr_obs, n_sdr, &rtk_sol);
                    }
                    /* Autonomous Earth-surface sub-satellite centroid seed to avoid
                     * origin (0,0,0) -> h=-6378 km -> exp(+739.9)=+Inf in tropo model. */
                    double seed_xyz[3] = { 0.0, 0.0, 0.0 };
                    bool have_seed = false;
                    if (have_last_sol_xyz) {
                        seed_xyz[0] = last_sol_xyz[0];
                        seed_xyz[1] = last_sol_xyz[1];
                        seed_xyz[2] = last_sol_xyz[2];
                        have_seed = true;
                    } else {
                        double cx = 0.0, cy = 0.0, cz = 0.0;
                        for (int oi = 0; oi < num_obs; oi++) {
                            cx += obs[oi].sv_x;
                            cy += obs[oi].sv_y;
                            cz += obs[oi].sv_z;
                        }
                        double cn = sqrt(cx * cx + cy * cy + cz * cz);
                        if (cn > 1e3) {
                            const double r_earth = 6371000.0;
                            seed_xyz[0] = (cx / cn) * r_earth;
                            seed_xyz[1] = (cy / cn) * r_earth;
                            seed_xyz[2] = (cz / cn) * r_earth;
                            have_seed = true;
                        }
                    }

                    /* Stage 1: vacuum geometric pre-solve (no Hatch mutation). */
                    pvt_solver_set_disable_atmos(false);
                    pvt_solver_set_enable_tropo(false);
                    pvt_solver_set_enable_iono(false);
                    pvt_config_t pre_cfg = PVT_CONFIG_DEFAULT;
                    pre_cfg.init_xyz = have_seed ? seed_xyz : NULL;
                    pre_cfg.max_iterations = 20;
                    pre_cfg.enable_raim = false;
                    pre_cfg.enable_alt_constraint = rx->cfg.alt_constraint;
                    pre_cfg.target_alt_m = rx->cfg.target_alt;
                    pre_cfg.hatch_bank = NULL;
                    pvt_solution_t pre_sol;
                    memset(&pre_sol, 0, sizeof(pre_sol));
                    if (pvt_wls_solve_v2(obs, num_obs, &pre_cfg, &pre_sol, NULL) == 0 &&
                        pre_sol.valid) {
                        seed_xyz[0] = pre_sol.x;
                        seed_xyz[1] = pre_sol.y;
                        seed_xyz[2] = pre_sol.z;
                        have_seed = true;
                    }

                    /* Stage 2 works on a copy so exact NeQuick-G corrections
                     * apply consistently to code and carrier without changing
                     * the Stage-1 geometry input or S3 observation indices. */
                    pvt_obs_t stage2_obs[MAX_SATS];
                    memcpy(stage2_obs, obs, (size_t)num_obs * sizeof(stage2_obs[0]));
                    bool exact_iono_applied = false;
                    if (eff_iono && nequick_found && have_seed) {
                        uint32_t iono_week = nequick_week ? nequick_week : gst_week_anchor;
                        if (iono_week != 0u) {
                            Ionoutc_t ion;
                            memset(&ion, 0, sizeof(ion));
                            ion.enable = 1;
                            ion.vflag = 1;
                            for (int k = 0; k < 4; k++) ion.ai[k] = nequick_ai[k];
                            double g_sec = fmod(t_rx, 604800.0);
                            if (g_sec < 0.0) g_sec += 604800.0;
                            int32_t g_week = (int32_t)iono_week + (int32_t)floor(t_rx / 604800.0);
                            galtime_t g = {
                                .week = g_week,
                                .sec = g_sec,
                                .millisec = 0,
                                .sub_millisec = 0.0
                            };
                            double iono_delay_m[MAX_SATS];
                            if (e1b_file_exact_iono_delays(obs, num_obs, seed_xyz,
                                                           &ion, g, iono_delay_m)) {
                                for (int oi = 0; oi < num_obs; oi++) {
                                    stage2_obs[oi].pr -= iono_delay_m[oi];
                                    double wl = stage2_obs[oi].wavelength_m > 0.0
                                              ? stage2_obs[oi].wavelength_m
                                              : 299792458.0 / 1575.42e6;
                                    stage2_obs[oi].carrier_phase_cycles += iono_delay_m[oi] / wl;
                                }
                                exact_iono_applied = true;
                            }
                        }
                    }

                    bool cboc_smoothing_applied = false;
                    if (use_cboc_smoother) {
                        for (int oi = 0; oi < num_obs; oi++) {
                            pvt_obs_t *o = &stage2_obs[oi];
                            double wl = o->wavelength_m > 0.0
                                      ? o->wavelength_m
                                      : 299792458.0 / 1575.42e6;
                            bool slip = false;
                            gnss_hatch_filter_t *hf = NULL;
                            if (o->has_carrier_phase && isfinite(o->carrier_phase_cycles)) {
                                hf = gnss_hatch_bank_get(&eph_hatch_bank, o->prn, wl);
                                if (hf) {
                                    int hrc = gnss_hatch_filter_update_phase(
                                        hf, o->pr, o->carrier_phase_cycles,
                                        o->obs_time_s, o->var);
                                    slip = (hrc == 1);
                                    if (hf->initialized && hf->smoothed_var > 0.0)
                                        o->var = hf->smoothed_var;
                                }
                            }
                            double sm = o->pr;
                            if (obs_cn0[oi] <= CBOC_SMOOTH_MAX_CN0) {
                                sm = e1b_cboc_smooth_update(
                                    cboc_smoothers, &n_cboc_smoothers, o->prn,
                                    o->pr, o->carrier_phase_cycles, o->obs_time_s,
                                    wl, slip);
                            } else if (hf && hf->initialized &&
                                       isfinite(hf->smoothed_pr)) {
                                sm = hf->smoothed_pr;
                            }
                            if (isfinite(sm)) {
                                o->pr = sm;
                                cboc_smoothing_applied = true;
                            }
                        }
                    }
                    if (eff_iono && nequick_found)
                        pvt_solver_set_nequick_params(nequick_ai, nequick_month, nequick_tow);
                    pvt_solver_set_disable_atmos(false);
                    pvt_solver_set_enable_tropo(eff_tropo);
                    pvt_solver_set_enable_iono(eff_iono && nequick_found && !exact_iono_applied);
                    pvt_config_t pvt_cfg = PVT_CONFIG_DEFAULT;
                    if (have_seed) pvt_cfg.init_xyz = seed_xyz;
                    pvt_cfg.max_iterations = 20;
                    pvt_cfg.enable_raim = eff_raim;
                    pvt_cfg.enable_alt_constraint = rx->cfg.alt_constraint;
                    pvt_cfg.target_alt_m = rx->cfg.target_alt;
                    pvt_cfg.hatch_bank = (eff_hatch && !use_cboc_smoother) ? &eph_hatch_bank : NULL;
                    pvt_solution_t sol;
                    memset(&sol, 0, sizeof(sol));
                    pvt_solve_details_v2_t det;
                    memset(&det, 0, sizeof(det));
                    det.struct_size = (uint32_t)sizeof(det);
                    det.abi_version = PVT_SOLVE_DETAILS_V2_ABI_VERSION;
                    if (pvt_wls_solve_v2(stage2_obs, num_obs, &pvt_cfg, &sol, &det) == 0 &&
                        sol.valid) {
                        if (cboc_smoothing_applied)
                            det.smoothing_applied = 1u;
                        /* Min-WSSE FDE can select an ill-conditioned subset whose
                         * geometry absorbs a code-tracking glitch into a large
                         * position error. Prefer the full solution when the excluded
                         * subset's PDOP is much worse than the all-in-view geometry. */
                        e1b_pvt_raim_fallback_solve(stage2_obs, num_obs, &pvt_cfg,
                                                    &pre_sol, &sol, &det);
                        /* On a cold start a partial constellation can produce a
                         * degenerate 4-SV geometry or fewer than six healthy
                         * observations while the remaining channels are still
                         * completing their first Word-5 page. Withhold up to two
                         * such under-constrained/high-PDOP epochs instead of
                         * seeding the solution history/NMEA/truth stats with them. */
                        int accepted_count = (det.accepted_count > 0)
                                           ? det.accepted_count
                                           : (num_obs - sol.raim_excluded_count);
                        if (accepted_count < 0)
                            accepted_count = 0;
                        bool cold_start_deferred =
                            rx->n_fixes == 0 && cold_start_deferrals < 2 &&
                            (accepted_count < 6 ||
                             (isfinite(sol.pdop) && sol.pdop > 4.0));
                        if (cold_start_deferred) {
                            cold_start_deferrals++;
                        } else {
                        last_sol_xyz[0] = sol.x;
                        last_sol_xyz[1] = sol.y;
                        last_sol_xyz[2] = sol.z;
                        have_last_sol_xyz = true;
                        e1b_output_nmea(&sol, t_rx, stdout);
                        if (have_truth_xyz) {
                            double dx = sol.x - truth_xyz_run[0];
                            double dy = sol.y - truth_xyz_run[1];
                            double dz = sol.z - truth_xyz_run[2];
                            truth_err_sum_all += sqrt(dx*dx + dy*dy + dz*dz);
                            truth_err_cnt_all++;
                        }
                        double ecef[3] = {sol.x, sol.y, sol.z};
                        double llh[3] = {0.0, 0.0, 0.0};
                        xyz2llh(llh, ecef);
                        double lat_deg = llh[0] * (180.0 / M_PI);
                        double lon_deg = gnss_normalize_lon_deg(llh[1] * (180.0 / M_PI));
                        double alt_m = llh[2];

                        if (rx->n_fixes < E1B_MAX_JSON_FIXES) {
                            e1b_json_fix_t *f = &rx->fixes[rx->n_fixes++];
                            f->tow_s = t_rx;
                            f->lat_deg = lat_deg;
                            f->lon_deg = lon_deg;
                            f->alt_m = alt_m;
                            f->ecef[0] = sol.x;
                            f->ecef[1] = sol.y;
                            f->ecef[2] = sol.z;
                            f->pdop = sol.pdop;
                        }

                        if (rx->s3_exporter) {
                            gnss_json_obs_v2_t s3_obs[GNSS_JSON_V2_MAX_OBS];
                            memset(s3_obs, 0, sizeof(s3_obs));
                            uint32_t n_s3_obs = 0;
                            int32_t agg_nav_source = GNSS_NAV_SOURCE_UNKNOWN;
                            for (int a = 0; a < det.accepted_count && n_s3_obs < GNSS_JSON_V2_MAX_OBS; a++) {
                                int oi = det.accepted_orig_idx[a];
                                if (oi < 0 || oi >= num_obs) continue;
                                const E1B_Channel_t *ch = &rx->chans[obs_ch_idx[oi]];
                                bool rf_eph = ch->nav.eph_from_rf &&
                                              e1b_ephemeris_is_valid(&ch->nav.eph) &&
                                              ((ch->nav.eph.eph_mask & 0x3Eu) == 0x3Eu) &&
                                              (ch->nav.crc_ok > 0);
                                int32_t obs_src = rf_eph ? GNSS_NAV_SOURCE_SAME_SESSION_RF
                                                         : GNSS_NAV_SOURCE_EXTERNAL_RINEX;
                                if (n_s3_obs == 0) {
                                    agg_nav_source = obs_src;
                                } else if (agg_nav_source != obs_src) {
                                    agg_nav_source = GNSS_NAV_SOURCE_MIXED;
                                }
                                double age_s = t_rx - ch->nav.eph.toe.sec;
                                while (age_s > 302400.0) age_s -= 604800.0;
                                while (age_s < -302400.0) age_s += 604800.0;

                                gnss_json_obs_v2_t *so = &s3_obs[n_s3_obs++];
                                so->struct_size      = (uint32_t)sizeof(*so);
                                so->abi_version      = GNSS_JSON_OBS_V2_ABI_VERSION;
                                so->constellation    = GNSS_SYS_GAL;
                                so->sat_id           = (int32_t)obs[oi].prn;
                                so->signal_id        = 7; /* Galileo E1-B */
                                so->freq_channel_k   = 0;
                                so->orig_row_idx     = oi;
                                so->nav_source       = obs_src;
                                so->iod              = rf_eph
                                                     ? ((ch->nav.committed_iodnav >= 0) ? ch->nav.committed_iodnav : (int32_t)ch->nav.eph.iode)
                                                     : (int32_t)ch->nav.eph.iode;
                                so->nav_age_s        = isfinite(age_s) ? age_s : NAN;
                                so->healthy          = e1b_channel_is_healthy_for_pvt(ch) ? 1u : 0u;
                                so->crc_valid        = rf_eph ? 1u : 0u;
                                so->nav_check_type   = rf_eph ? GNSS_NAV_CHECK_CRC24Q : GNSS_NAV_CHECK_NONE;
                                so->nav_check_passed = rf_eph ? 1u : 0u;
                                so->osnma_state      = ch->nav.osnma.authenticated ? GNSS_OSNMA_AUTHENTICATED
                                                     : (ch->nav.osnma.osnma_active ? GNSS_OSNMA_AUTH_PENDING
                                                                                   : GNSS_OSNMA_UNAVAILABLE);
                                so->nav_arrival_s    = rf_eph ? ch->nav.eph_arrival_s : NAN;
                                so->osnma_auth_s     = NAN;
                            }

                            uint32_t aiding_flags = (rx->cfg.alt_constraint || det.alt_constraint_applied)
                                                  ? GNSS_AIDING_ALTITUDE : GNSS_AIDING_NONE;
                            if (aiding_flags != GNSS_AIDING_NONE) {
                                ever_aided_state = true;
                            }

                            gnss_json_fix_v2_t s3_fix;
                            memset(&s3_fix, 0, sizeof(s3_fix));
                            s3_fix.struct_size           = (uint32_t)sizeof(s3_fix);
                            s3_fix.abi_version           = GNSS_JSON_FIX_V2_ABI_VERSION;
                            s3_fix.sample_epoch          = total_periods * (uint64_t)n;
                            s3_fix.tow_s                 = ts;
                            s3_fix.lat_deg               = lat_deg;
                            s3_fix.lon_deg               = lon_deg;
                            s3_fix.alt_m                 = alt_m;
                            s3_fix.ecef[0]               = sol.x;
                            s3_fix.ecef[1]               = sol.y;
                            s3_fix.ecef[2]               = sol.z;
                            s3_fix.clk_bias_s            = sol.dt;
                            s3_fix.pdop                  = sol.pdop;
                            s3_fix.hdop                  = sol.hdop;
                            s3_fix.vdop                  = sol.vdop;
                            s3_fix.wsse                  = sol.wsse;
                            s3_fix.hpl_m                 = sol.hpl_m;
                            s3_fix.vpl_m                 = sol.vpl_m;
                            s3_fix.pl_available          = det.pl_available;
                            s3_fix.pl_unavailable_reason = det.pl_unavailable_reason;
                            s3_fix.ifb_policy            = det.ifb_policy;
                            s3_fix.effective_dof         = det.effective_dof;
                            s3_fix.raim_alert            = sol.raim_alert ? 1u : 0u;
                            s3_fix.raim_excluded_count   = det.rejected_raim_count;
                            s3_fix.validity              = GNSS_FIX_VALIDITY_VALID;
                            s3_fix.nav_source            = agg_nav_source;
                            s3_fix.estimator             = det.smoothing_applied ? GNSS_ESTIMATOR_HATCH_WLS : GNSS_ESTIMATOR_WLS;
                            s3_fix.smoothing_applied     = det.smoothing_applied ? GNSS_SMOOTHING_HATCH : GNSS_SMOOTHING_NONE;
                            s3_fix.input_mode            = rx->rec.is_pipe
                                                         ? GNSS_INPUT_MODE_PIPE : GNSS_INPUT_MODE_FILE_REPLAY;
                            s3_fix.aiding_flags          = aiding_flags;
                            s3_fix.ever_aided            = ever_aided_state ? 1u : 0u;
                            s3_fix.membership_known      = 1u;
                            s3_fix.obs                   = s3_obs;
                            s3_fix.obs_count             = n_s3_obs;
                            s3_fix.obs_stride            = (uint32_t)sizeof(s3_obs[0]);
                            gnss_recv_json_v2_push_fix(rx->s3_exporter, &s3_fix);
                        }

                        if (rx->cfg.geo_exporter) {
                            gnss_track_epoch_t geo_ep;
                            memset(&geo_ep, 0, sizeof(geo_ep));
                            geo_ep.time_sys      = GNSS_TIME_SYS_GST;
                            int gst_week = (int)gst_week_anchor;
                            if (gst_week == 0) {
                                double utc_tow = 0.0;
                                if (gnss_gst_from_utc_epoch((double)time(NULL), &utc_tow, &gst_week) != 0)
                                    gst_week = 0;
                            }
                            int used_cnt = (det.accepted_count > 0) ? det.accepted_count : (num_obs - sol.raim_excluded_count);
                            if (used_cnt < 0) used_cnt = 0;
                            geo_ep.gps_week      = gst_week;
                            geo_ep.tow_s         = t_rx;
                            geo_ep.lat_deg       = lat_deg;
                            geo_ep.lon_deg       = lon_deg;
                            geo_ep.alt_ellip_m   = alt_m;
                            geo_ep.ecef_m[0]     = sol.x;
                            geo_ep.ecef_m[1]     = sol.y;
                            geo_ep.ecef_m[2]     = sol.z;
                            geo_ep.fix_quality   = 5;
                            geo_ep.num_sats_used = (uint8_t)used_cnt;
                            geo_ep.num_sats_trk  = (uint8_t)num_obs;
                            geo_ep.pdop          = sol.pdop;
                            geo_ep.hdop          = sol.hdop;
                            geo_ep.vdop          = sol.vdop;
                            geo_ep.clk_bias_s    = sol.dt;
                            for (int oi = 0; oi < num_obs && oi < GNSS_TRACK_MAX_SATS; oi++) {
                                bool used = (oi < PVT_MAX_MEMBERSHIP_OBS)
                                          ? ((det.accepted_mask & (1ULL << oi)) != 0ULL)
                                          : !(sol.raim_excluded_count > 0 && oi == sol.excluded_sv_idx);
                                geo_ep.sats[oi].sys_char     = 'E';
                                geo_ep.sats[oi].prn          = (uint8_t)obs[oi].prn;
                                geo_ep.sats[oi].nmea_sig_id  = 7;
                                geo_ep.sats[oi].doppler_hz   = (float)obs[oi].doppler_hz;
                                geo_ep.sats[oi].used_in_pvt  = used;
                                geo_ep.sats[oi].has_sat_ecef = true;
                                geo_ep.sats[oi].sat_ecef_m[0] = obs[oi].sv_x;
                                geo_ep.sats[oi].sat_ecef_m[1] = obs[oi].sv_y;
                                geo_ep.sats[oi].sat_ecef_m[2] = obs[oi].sv_z;
                            }
                            gnss_geo_exporter_push_epoch((gnss_geo_exporter_t *)rx->cfg.geo_exporter, &geo_ep);
                        }
                        }
                    }
                    pvt_solver_set_enable_tropo(eff_tropo);
                    pvt_solver_set_enable_iono(eff_iono);
                }
            }
        }

        /* Current period becomes the previous period for the next window. */
        memmove(rx->window, rx->window + n, (size_t)n * sizeof(Complex_f_t));
        total_periods++;
    }

    if (realtime_active) {
        atomic_store_explicit(&ring_stop, true, memory_order_release);
        gnss_rt_ring_close(&ring);
        pthread_join(prod_thread, NULL);
        gnss_rt_ring_free(&ring);
    }

    if (rtk_ctx) {
        gnss_rtk_destroy(rtk_ctx);
    }

    if (rx->s3_exporter) {
        gnss_recv_json_v2_stats_t s3_st;
        memset(&s3_st, 0, sizeof(s3_st));
        if (gnss_recv_json_v2_close(rx->s3_exporter, &s3_st) != 0 || !s3_st.receipt_complete) {
            fprintf(stderr, "[E1B] S3 JSONL exporter incomplete (lost=%llu, errs=%llu)\n",
                    (unsigned long long)s3_st.lost_events,
                    (unsigned long long)s3_st.sink_errors);
            rx->s3_receipt_complete = false;
        }
        rx->s3_exporter = NULL;
    }

    /* Evaluate truth gate if requested (uncapped across all valid epochs) */
    if (have_truth_xyz) {
        rx->truth_3d_error = (truth_err_cnt_all > 0) ? (truth_err_sum_all / (double)truth_err_cnt_all) : 9999.0;
        double limit = (rx->cfg.max_pos_error > 0.0) ? rx->cfg.max_pos_error : 100.0;
        rx->truth_pass = (rx->truth_3d_error <= limit);
        rx->truth_evaluated = true;
        printf("    [TRUTH GATE] 3D Error: %.2f m over %llu epochs (limit: %.1f m) -> %s\n",
               rx->truth_3d_error, (unsigned long long)truth_err_cnt_all, limit,
               rx->truth_pass ? "PASS" : "FAIL");
    }
}


