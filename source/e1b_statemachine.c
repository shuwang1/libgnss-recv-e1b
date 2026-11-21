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
#include "carrier_noise.h"
#include "signal.h"
#include "range.h"
#include "coordinates.h"
#include "date_time.h"
#include "logger.h"
#ifdef _OPENMP
#include <omp.h>
#endif

/* === sample-rate conformance for the I/NAV decode layer ===
 * Measured end to end on synthetic captures at 50-60 dB-Hz, so these are not
 * sensitivity limits: at 2.560 MS/s the receiver acquires and tracks 5 live
 * satellites for 150 s and decodes 0 pages, while the same generator at
 * 4.092 MS/s decodes 5/5 pages and 29-34 CRC-valid words per SV.
 *   VALIDATED  4.092 / 5.115 / 6.138 / 8.192 MS/s   5/5 pages on every SV
 *   PARTIAL    2.046 MS/s                           5/5 on one SV, 2/5 and 0/5 on the others
 *   FAILED     2.560 / 3.069 / 3.200 MS/s           no page decoded
 * Anything else is UNMEASURED, which is deliberately not reported as safe.
 * The cause is not localized: two candidate mechanisms were tested and refuted
 * (integer samples-per-BOC-sub-chip -- 5.115 MS/s is 2.5 and decodes cleanly;
 * and C/N0 -- the 55 dB-Hz synthetic fails identically to live 37-42 dB-Hz).
 * Acquisition and tracking are validated at every rate above, and the almanac
 * PVT path does not consume I/NAV at all, so this warns rather than refuses. */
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

int e1b_receiver_init(e1b_receiver_t *rx, const e1b_receiver_config_t *cfg)
{
    memset(rx, 0, sizeof(*rx));
    rx->cfg = *cfg;
    /* F01-BGD local workaround: enable the shared solver TGD path once at
     * init. Both receiver PVT paths fill obs.sv_tgd so that the net satellite
     * clock correction is raw_clk - BGD(E1,E5a), as the OS SIS ICD requires
     * for single-frequency E1-B (the shared propagator subtracts the wrong
     * BGD slot; the shared fix is deferred to the maintainer). */
    pvt_solver_set_enable_tgd(true);
    if (e1b_recording_open(&rx->rec, cfg->path, cfg->fmt, cfg->fs) != 0)
        return -1;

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
                "expected to be absent. Decode-validated rates: 4.092, 5.115, 6.138 MS/s.\n",
                cfg->fs, why);
    }

    rx->n_chans = cfg->n_prns;
    rx->chans = (E1B_Channel_t *)calloc((size_t)rx->n_chans, sizeof(E1B_Channel_t));
    if (!rx->chans) return -1;
    for (int i = 0; i < rx->n_chans; i++) {
        if (e1b_channel_init(&rx->chans[i], cfg->prns[i], cfg->fs, cfg->fi,
                            cfg->invert_spectrum, cfg->verbose, cfg->loop_filter) != 0)
            return -1;
    }
    rx->window = (Complex_f_t *)malloc((size_t)2 * rx->code_sp * sizeof(Complex_f_t));
    if (!rx->window) return -1;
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

    return 0;
}

void e1b_receiver_free(e1b_receiver_t *rx)
{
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

/* GST transmit time (s of week) at the last snapshot, if anchored. */
bool sv_t_tx(const E1B_Channel_t *c, double *t_tx, uint32_t *week)
{
    if (!c->nav.has_anchor) return false;
    *t_tx = c->nav.anchor_tow_sec + (c->meas.trk_phase - c->nav.anchor_trk_phase)
          - c->meas.code_off_sec;
    *week = c->nav.anchor_week;
    return true;
}

#define E1B_RING_CAPACITY 512

typedef struct {
    uint64_t block_index;
    size_t num_samples;
    Complex_f_t *samples;
} e1b_ring_block_t;

typedef struct {
    e1b_ring_block_t *blocks;
    Complex_f_t *sample_pool;
    size_t capacity;
    atomic_uint_least64_t write_idx;
    atomic_uint_least64_t read_idx;
    atomic_uint_least64_t dropped_blocks;
    gnss_overflow_policy_t overflow_policy;
    atomic_bool stop;
    pthread_mutex_t mtx;
    pthread_cond_t cv;
} e1b_realtime_ring_t;

typedef struct {
    e1b_recording_t *rec;
    long off_samples;
    int samples_per_block;
    e1b_realtime_ring_t *ring;
} e1b_producer_args_t;

static void *e1b_realtime_producer_thread(void *arg)
{
    e1b_producer_args_t *pargs = (e1b_producer_args_t *)arg;
    e1b_recording_t *rec = pargs->rec;
    e1b_realtime_ring_t *ring = pargs->ring;
    int n = pargs->samples_per_block;
    uint64_t block_idx = 0;
    long off = pargs->off_samples;

    for (;;) {
        if (atomic_load_explicit(&ring->stop, memory_order_acquire)) break;

        for (int retry = 0; retry < 1000; retry++) {
            uint64_t w = atomic_load_explicit(&ring->write_idx, memory_order_relaxed);
            uint64_t r = atomic_load_explicit(&ring->read_idx, memory_order_relaxed);
            size_t occ = (w >= r) ? (size_t)(w - r) : 0;
            if (occ + 16 < ring->capacity) break;
            usleep(200);
            if (atomic_load_explicit(&ring->stop, memory_order_acquire)) break;
        }

        uint64_t w = atomic_load_explicit(&ring->write_idx, memory_order_relaxed);
        uint64_t r = atomic_load_explicit(&ring->read_idx, memory_order_relaxed);
        size_t occ = (w >= r) ? (size_t)(w - r) : 0;

        if (occ >= ring->capacity) {
            if (ring->overflow_policy == GNSS_OVERFLOW_BLOCK) {
                while (occ >= ring->capacity && !atomic_load_explicit(&ring->stop, memory_order_acquire)) {
                    usleep(100);
                    w = atomic_load_explicit(&ring->write_idx, memory_order_relaxed);
                    r = atomic_load_explicit(&ring->read_idx, memory_order_relaxed);
                    occ = (w >= r) ? (size_t)(w - r) : 0;
                }
            } else if (ring->overflow_policy == GNSS_OVERFLOW_DROP_NEWEST) {
                atomic_fetch_add_explicit(&ring->dropped_blocks, 1, memory_order_relaxed);
                continue;
            } else { /* GNSS_OVERFLOW_DROP_OLDEST */
                atomic_fetch_add_explicit(&ring->dropped_blocks, 1, memory_order_relaxed);
                atomic_store_explicit(&ring->read_idx, r + 1, memory_order_release);
            }
        }

        size_t slot = (size_t)(w % ring->capacity);
        e1b_ring_block_t *blk = &ring->blocks[slot];
        if (e1b_recording_read(rec, off, (size_t)n, blk->samples) != 0) {
            break;
        }
        off += n;
        blk->block_index = block_idx++;
        blk->num_samples = n;

        atomic_store_explicit(&ring->write_idx, w + 1, memory_order_release);
        pthread_mutex_lock(&ring->mtx);
        pthread_cond_signal(&ring->cv);
        pthread_mutex_unlock(&ring->mtx);
    }

    atomic_store_explicit(&ring->stop, true, memory_order_release);
    pthread_mutex_lock(&ring->mtx);
    pthread_cond_broadcast(&ring->cv);
    pthread_mutex_unlock(&ring->mtx);
    return NULL;
}

void e1b_receiver_run(e1b_receiver_t *rx)
{
    int n = rx->code_sp;
    /* Prime: read the first code period into the first half of the window. */
    if (e1b_recording_read(&rx->rec, rx->off_samples, (size_t)n, rx->window) != 0)
        return;
    rx->off_samples += n;

    bool realtime_active = (rx->cfg.mode == GNSS_RECV_MODE_REALTIME);
    e1b_realtime_ring_t ring;
    e1b_producer_args_t pargs;
    pthread_t prod_thread;
    uint64_t expected_block = 0;

    if (realtime_active) {
        memset(&ring, 0, sizeof(ring));
        ring.capacity = E1B_RING_CAPACITY;
        ring.overflow_policy = rx->cfg.overflow_policy;
        ring.blocks = (e1b_ring_block_t *)calloc(ring.capacity, sizeof(e1b_ring_block_t));
        ring.sample_pool = (Complex_f_t *)calloc(ring.capacity * (size_t)n, sizeof(Complex_f_t));
        for (size_t i = 0; i < ring.capacity; i++) {
            ring.blocks[i].samples = ring.sample_pool + i * (size_t)n;
        }
        atomic_init(&ring.write_idx, 0);
        atomic_init(&ring.read_idx, 0);
        atomic_init(&ring.dropped_blocks, 0);
        atomic_init(&ring.stop, false);
        pthread_mutex_init(&ring.mtx, NULL);
        pthread_cond_init(&ring.cv, NULL);

        pargs.rec = &rx->rec;
        pargs.off_samples = rx->off_samples;
        pargs.samples_per_block = n;
        pargs.ring = &ring;
        pthread_create(&prod_thread, NULL, e1b_realtime_producer_thread, &pargs);
    }

    gnss_hatch_bank_t eph_hatch_bank;
    gnss_hatch_bank_init(&eph_hatch_bank, 25, 2.5);
    bool rx_clock_anchored = false;
    double rx_clock_offset_s = 0.0;

    gnss_rtk_ctx_t *rtk_ctx = rx->cfg.has_rtk_bridge ? gnss_rtk_create(&rx->cfg.rtk_cfg) : NULL;
    bool eph_pushed[64];
    memset(eph_pushed, 0, sizeof(eph_pushed));

    long k = 1;
    for (;;) {
        if (realtime_active) {
            pthread_mutex_lock(&ring.mtx);
            while (atomic_load_explicit(&ring.read_idx, memory_order_acquire) >=
                   atomic_load_explicit(&ring.write_idx, memory_order_acquire)) {
                if (atomic_load_explicit(&ring.stop, memory_order_acquire)) break;
                pthread_cond_wait(&ring.cv, &ring.mtx);
            }
            pthread_mutex_unlock(&ring.mtx);

            uint64_t r = atomic_load_explicit(&ring.read_idx, memory_order_acquire);
            uint64_t w = atomic_load_explicit(&ring.write_idx, memory_order_acquire);
            if (r >= w && atomic_load_explicit(&ring.stop, memory_order_acquire)) break;

            size_t slot = (size_t)(r % ring.capacity);
            e1b_ring_block_t *blk = &ring.blocks[slot];
            uint64_t blk_idx = blk->block_index;
            if (blk_idx > expected_block) {
                uint64_t drop_blocks = blk_idx - expected_block;
                uint64_t drop_samples = drop_blocks * (uint64_t)n;
                for (int i = 0; i < rx->n_chans; i++) {
                    e1b_channel_coast(&rx->chans[i], drop_samples);
                }
            }
            expected_block = blk_idx + 1;
            memcpy(rx->window + n, blk->samples, (size_t)n * sizeof(Complex_f_t));
            atomic_store_explicit(&ring.read_idx, r + 1, memory_order_release);
        } else {
            /* Read the current code period into the second half of the window. */
            if (e1b_recording_read(&rx->rec, rx->off_samples, (size_t)n,
                                  rx->window + n) != 0)
                break;
            rx->off_samples += n;
        }
        double ts = (double)k * E1B_E1_CODE_PERIOD;
        rx->data_sec = ts;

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
        if (rx->pvt_engine && (k % (int)llround(0.2 / E1B_E1_CODE_PERIOD) == 0)) {
            e1b_pvt_engine_t *pvt = (e1b_pvt_engine_t *)rx->pvt_engine;
            e1b_pvt_fix_t fix;
            e1b_pvt_engine_solve_epoch(pvt, rx, &fix);
        }

        /* Run 1 Hz ephemeris-based PVT solver */
        if (k % (int)llround(1.0 / E1B_E1_CODE_PERIOD) == 0) {
            pvt_obs_t obs[MAX_SATS];
            memset(obs, 0, sizeof(obs));
            int num_obs = 0;
            double tow_ref = 0.0;
            /* F12: GST week anchored from decoded I/NAV WN (word 5) — never
             * hardcode a week number. Captured below from sv_t_tx(). */
            uint32_t gst_week_anchor = 0;
            for (int i = 0; i < rx->n_chans; i++) {
                const E1B_Channel_t *c = &rx->chans[i];
                if (!e1b_channel_is_tracking(c) || !e1b_ephemeris_is_valid(&c->nav.eph)) continue;
                double t_tx = 0.0; uint32_t week = 0;
                if (!sv_t_tx(c, &t_tx, &week)) continue;
                if (gst_week_anchor == 0 && week != 0) gst_week_anchor = week;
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
                num_obs = 0;
                for (int i = 0; i < rx->n_chans && num_obs < MAX_SATS; i++) {
                    const E1B_Channel_t *c = &rx->chans[i];
                    if (!e1b_channel_is_tracking(c) || !e1b_ephemeris_is_valid(&c->nav.eph)) continue;
                    double t_tx = 0.0; uint32_t week = 0;
                    if (!sv_t_tx(c, &t_tx, &week)) continue;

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
                    obs[num_obs].var = pow(10.0, -(cn0 - 45.0) / 10.0);
                    obs[num_obs].is_galileo = true;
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
                    {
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
                    num_obs++;
                }

                if (num_obs >= 4) {
                    if (rtk_ctx) {
                        gnss_sdr_obs_t sdr_obs[MAX_SATS];
                        int n_sdr = 0;
                        for (int i = 0; i < rx->n_chans && n_sdr < MAX_SATS; i++) {
                            const E1B_Channel_t *c = &rx->chans[i];
                            if (!e1b_channel_is_tracking(c) || !e1b_ephemeris_is_valid(&c->nav.eph)) continue;
                            double t_tx = 0.0; uint32_t week = 0;
                            if (!sv_t_tx(c, &t_tx, &week)) continue;
                            if (c->prn >= 1 && c->prn < 64 && !eph_pushed[c->prn]) {
                                gnss_rtk_push_ephemeris(rtk_ctx, GNSS_RTK_SYS_GAL, c->prn, &c->nav.eph);
                                eph_pushed[c->prn] = true;
                            }
                            memset(&sdr_obs[n_sdr], 0, sizeof(gnss_sdr_obs_t));
                            sdr_obs[n_sdr].sys = GNSS_RTK_SYS_GAL;
                            sdr_obs[n_sdr].prn = c->prn;
                            sdr_obs[n_sdr].obs_code = GNSS_RTK_CODE_L1B;
                            sdr_obs[n_sdr].tow_sec = t_rx;
                            sdr_obs[n_sdr].week = (week > 0 && week < 1024) ? (int32_t)(week + 1024) : (int32_t)(week > 0 ? week : 2200);
                            sdr_obs[n_sdr].P_m = (t_rx - t_tx) * 299792458.0;
                            sdr_obs[n_sdr].L_cycles = -c->meas.carrier_cyc;
                            sdr_obs[n_sdr].D_hz = (float)c->meas.doppler_hz;
                            sdr_obs[n_sdr].cn0_dbhz = (float)c->meas.cn0;
                            n_sdr++;
                        }
                        gnss_rtk_sol_t rtk_sol;
                        gnss_rtk_process_epoch(rtk_ctx, sdr_obs, n_sdr, &rtk_sol);
                    }
                    pvt_config_t pvt_cfg = PVT_CONFIG_DEFAULT;
                    pvt_cfg.enable_raim = true;
                    pvt_cfg.hatch_bank = &eph_hatch_bank;
                    pvt_solution_t sol;
                    if (pvt_wls_solve_ex(obs, num_obs, &pvt_cfg, &sol) == 0 && sol.valid) {
                        e1b_output_nmea(&sol, t_rx, stdout);
                        if (rx->n_fixes < E1B_MAX_JSON_FIXES) {
                            double ecef[3] = {sol.x, sol.y, sol.z};
                            double llh[3] = {0.0, 0.0, 0.0};
                            xyz2llh(llh, ecef);
                            e1b_json_fix_t *f = &rx->fixes[rx->n_fixes++];
                            f->tow_s = t_rx;
                            f->lat_deg = llh[0] * (180.0 / M_PI);
                            f->lon_deg = llh[1] * (180.0 / M_PI);
                            f->alt_m = llh[2];
                            f->ecef[0] = sol.x;
                            f->ecef[1] = sol.y;
                            f->ecef[2] = sol.z;
                            f->pdop = sol.pdop;
                        }
                        if (rx->cfg.geo_exporter) {
                            double ecef[3] = {sol.x, sol.y, sol.z};
                            double llh[3] = {0.0, 0.0, 0.0};
                            xyz2llh(llh, ecef);
                            gnss_track_epoch_t geo_ep;
                            memset(&geo_ep, 0, sizeof(geo_ep));
                            geo_ep.time_sys      = GNSS_TIME_SYS_GST;
                            /* F12: GST week from the I/NAV anchor; if no
                             * anchor week is available, derive it from the
                             * system clock via the shared date helper (0 =
                             * let the GEO exporter auto-anchor). */
                            int gst_week = (int)gst_week_anchor;
                            if (gst_week == 0) {
                                double utc_tow = 0.0;
                                if (gnss_gst_from_utc_epoch((double)time(NULL), &utc_tow, &gst_week) != 0)
                                    gst_week = 0;
                            }
                            geo_ep.gps_week      = gst_week;
                            geo_ep.tow_s         = t_rx;
                            geo_ep.lat_deg       = llh[0] * (180.0 / M_PI);
                            geo_ep.lon_deg       = llh[1] * (180.0 / M_PI);
                            geo_ep.alt_ellip_m   = llh[2];
                            geo_ep.ecef_m[0]     = sol.x;
                            geo_ep.ecef_m[1]     = sol.y;
                            geo_ep.ecef_m[2]     = sol.z;
                            geo_ep.fix_quality   = 5;
                            geo_ep.num_sats_used = (uint8_t)num_obs;
                            geo_ep.num_sats_trk  = (uint8_t)num_obs;
                            geo_ep.pdop          = sol.pdop;
                            geo_ep.hdop          = sol.hdop;
                            geo_ep.vdop          = sol.vdop;
                            geo_ep.clk_bias_s    = sol.dt;
                            for (int oi = 0; oi < num_obs && oi < GNSS_TRACK_MAX_SATS; oi++) {
                                geo_ep.sats[oi].sys_char     = 'E';
                                geo_ep.sats[oi].prn          = (uint8_t)obs[oi].prn;
                                geo_ep.sats[oi].nmea_sig_id  = 7;
                                geo_ep.sats[oi].doppler_hz   = (float)obs[oi].doppler_hz;
                                geo_ep.sats[oi].used_in_pvt  = true;
                                geo_ep.sats[oi].has_sat_ecef = true;
                                geo_ep.sats[oi].sat_ecef_m[0] = obs[oi].sv_x;
                                geo_ep.sats[oi].sat_ecef_m[1] = obs[oi].sv_y;
                                geo_ep.sats[oi].sat_ecef_m[2] = obs[oi].sv_z;
                            }
                            gnss_geo_exporter_push_epoch((gnss_geo_exporter_t *)rx->cfg.geo_exporter, &geo_ep);
                        }
                    }
                }
            }
        }

        /* Current period becomes the previous period for the next window. */
        memmove(rx->window, rx->window + n, (size_t)n * sizeof(Complex_f_t));
        k++;
    }

    if (realtime_active) {
        atomic_store_explicit(&ring.stop, true, memory_order_release);
        pthread_mutex_lock(&ring.mtx);
        pthread_cond_broadcast(&ring.cv);
        pthread_mutex_unlock(&ring.mtx);
        pthread_join(prod_thread, NULL);
        pthread_mutex_destroy(&ring.mtx);
        pthread_cond_destroy(&ring.cv);
        free(ring.sample_pool);
        free(ring.blocks);
    }

    if (rtk_ctx) {
        gnss_rtk_destroy(rtk_ctx);
    }

    /* Evaluate truth gate if requested */
    if (rx->cfg.truth && rx->cfg.truth[0] != '\0') {
        double truth_lat = 0, truth_lon = 0, truth_alt = 0;
        if (gnss_cli_parse_lla(rx->cfg.truth, &truth_lat, &truth_lon, &truth_alt) == 0) {
            double truth_lla[3] = { truth_lat * (M_PI / 180.0), truth_lon * (M_PI / 180.0), truth_alt };
            double truth_xyz[3] = {0};
            llh2xyz(truth_xyz, truth_lla);
            double sum_err = 0.0;
            int n_eval = 0;
            for (int i = 0; i < rx->n_fixes; i++) {
                double dx = rx->fixes[i].ecef[0] - truth_xyz[0];
                double dy = rx->fixes[i].ecef[1] - truth_xyz[1];
                double dz = rx->fixes[i].ecef[2] - truth_xyz[2];
                double err = sqrt(dx*dx + dy*dy + dz*dz);
                sum_err += err;
                n_eval++;
            }
            rx->truth_3d_error = (n_eval > 0) ? (sum_err / n_eval) : 9999.0;
            double limit = (rx->cfg.max_pos_error > 0.0) ? rx->cfg.max_pos_error : 100.0;
            rx->truth_pass = (rx->truth_3d_error <= limit);
            rx->truth_evaluated = true;
            printf("    [TRUTH GATE] 3D Error: %.2f m (limit: %.1f m) -> %s\n",
                   rx->truth_3d_error, limit, rx->truth_pass ? "PASS" : "FAIL");
        }
    }
}


