#include "receiver.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "pvt_solver.h"
#include "output.h"
#include "satellite_pvt.h"
#include "pvt_engine.h"
#include "range.h"
#include "coordinates.h"
#include "date_time.h"

/* === sample-rate conformance for the I/NAV decode layer ===
 * Measured end to end on synthetic captures at 50-60 dB-Hz, so these are not
 * sensitivity limits: at 2.560 MS/s the receiver acquires and tracks 5 live
 * satellites for 150 s and decodes 0 pages, while the same generator at
 * 4.092 MS/s decodes 5/5 pages and 29-34 CRC-valid words per SV.
 *   VALIDATED  4.092 / 5.115 / 6.138 MS/s   5/5 pages on every SV
 *   PARTIAL    2.046 MS/s                   5/5 on one SV, 2/5 and 0/5 on the others
 *   FAILED     2.560 / 3.069 / 3.200 MS/s   no page decoded
 * Anything else is UNMEASURED, which is deliberately not reported as safe.
 * The cause is not localized: two candidate mechanisms were tested and refuted
 * (integer samples-per-BOC-sub-chip -- 5.115 MS/s is 2.5 and decodes cleanly;
 * and C/N0 -- the 55 dB-Hz synthetic fails identically to live 37-42 dB-Hz).
 * Acquisition and tracking are validated at every rate above, and the almanac
 * PVT path does not consume I/NAV at all, so this warns rather than refuses. */
static const double fs_decode_validated[] = { 4092000.0, 5115000.0, 6138000.0 };
static const double fs_decode_partial[]   = { 2046000.0 };
static const double fs_decode_failed[]    = { 2560000.0, 3069000.0, 3200000.0 };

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

/* Approximate GST time of week for 1 Hz ephemeris PVT.
 * First tries to get time from decoded navigation anchors (correct for recorded signals),
 * then falls back to system clock (only works for real-time processing). */
static double get_approx_gst_tow_static(const e1b_receiver_t *rx)
{
    /* 1. Try to get GST TOW from channel navigation anchors (decoded from signal) */
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        if (c->nav.has_anchor) {
            double t_tx = 0.0;
            uint32_t week = 0;
            if (sv_t_tx(c, &t_tx, &week)) {
                return t_tx + 0.079; /* nominal 79 ms flight time */
            }
        }
    }

    /* 2. Fall back to system clock (only works for real-time, not recorded signals) */
    time_t now = time(NULL);
    struct tm *gm = gmtime(&now);
    if (gm) {
        datetime_t dt;
        dt.y = gm->tm_year + 1900;
        dt.m = gm->tm_mon + 1;
        dt.d = gm->tm_mday;
        dt.hh = gm->tm_hour;
        dt.mm = gm->tm_min;
        dt.sec = (double)gm->tm_sec;
        gpstime_t g;
        date2gps(&dt, &g);
        double gst_tow = g.sec + 18.0;
        if (gst_tow >= 604800.0) gst_tow -= 604800.0;
        return gst_tow;
    }
    return 0.0;
}

static double s_1hz_anchor_ecef[3] = {0};
static bool s_1hz_anchor_init = false;

void e1b_receiver_run(e1b_receiver_t *rx)
{
    int n = rx->code_sp;
    /* Prime: read the first code period into the first half of the window. */
    if (e1b_recording_read(&rx->rec, rx->off_samples, (size_t)n, rx->window) != 0)
        return;
    rx->off_samples += n;

    long k = 1;
    for (;;) {
        /* Read the current code period into the second half of the window. */
        if (e1b_recording_read(&rx->rec, rx->off_samples, (size_t)n,
                              rx->window + n) != 0)
            break;
        rx->off_samples += n;
        double ts = (double)k * E1B_E1_CODE_PERIOD;
        rx->data_sec = ts;

        admit_acquisitions(rx);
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

        /* Run 1 Hz ephemeris-based PVT solver.
         * Three-stage approach matching the Go receiver:
         * 1. Compute satellite positions and centroid-based reference
         * 2. Initial unconstrained WLS to resolve 4-ms code period ambiguity
         * 3. Final constrained WLS with ambiguity-resolved pseudoranges */
        if (k % (int)llround(1.0 / E1B_E1_CODE_PERIOD) == 0) {
            /* Pre-scan: compute max transmit time from code phases (Go receiver approach).
             * rx_tow is derived from the code-phase grid, not the system clock, so that
             * raw pseudoranges are aligned to the code epoch structure. */
            double max_t_tx = -1.0;
            for (int i = 0; i < rx->n_chans; i++) {
                const E1B_Channel_t *c = &rx->chans[i];
                if (!e1b_channel_is_tracking(c) || !e1b_ephemeris_is_valid(&c->nav.eph))
                    continue;
                if (c->meas.cn0 < 22.0 || !c->nav.has_anchor) continue;
                double t_tx_tmp = 0.0;
                uint32_t week_tmp = 0;
                if (sv_t_tx(c, &t_tx_tmp, &week_tmp) && t_tx_tmp > max_t_tx)
                    max_t_tx = t_tx_tmp;
            }
            if (max_t_tx < 0.0) continue;
            double rx_tow = round((max_t_tx + 0.068) * 1000.0) / 1000.0;

            static int dbg_stage1_count = 0;
            int dbg_this = dbg_stage1_count++;
            int dbg_this_limited = (dbg_this >= 0 && dbg_this < 5) ? dbg_this : 999;
            /* Stage 1: compute satellite positions and centroid reference */
            struct {
                int ch_idx; double t_tx; double raw_pr;
                double sv_xyz[3]; gal_satpos_t sp;
            } raw_cands[MAX_SATS];
            int nraw = 0;
            double centroid[3] = {0};

            for (int i = 0; i < rx->n_chans && nraw < MAX_SATS; i++) {
                const E1B_Channel_t *c = &rx->chans[i];
                if (!e1b_channel_is_tracking(c)) continue;
                if (!e1b_ephemeris_is_valid(&c->nav.eph)) continue;
                if (c->meas.cn0 < 22.0) continue;
                if (!c->nav.has_anchor) continue;

                double t_tx = 0.0;
                uint32_t week = 0;
                if (!sv_t_tx(c, &t_tx, &week)) continue;

                double travel_time = rx_tow - t_tx;
                if (travel_time < 0.0) travel_time += 604800.0;
                if (travel_time > 0.2) continue;

                gal_satpos_t sp;
                if (predict_galileo_satellite_position(t_tx, c->prn, &c->nav.eph, &sp) != 0)
                    continue;

                raw_cands[nraw].ch_idx = i;
                raw_cands[nraw].t_tx = t_tx;
                raw_cands[nraw].raw_pr = 299792458.0 * travel_time;
                raw_cands[nraw].sv_xyz[0] = sp.X;
                raw_cands[nraw].sv_xyz[1] = sp.Y;
                raw_cands[nraw].sv_xyz[2] = sp.Z;
                raw_cands[nraw].sp = sp;
                centroid[0] += sp.X;
                centroid[1] += sp.Y;
                centroid[2] += sp.Z;
                nraw++;
            }

            if (nraw < 4) {
                if (dbg_this_limited < 5)
                    fprintf(stderr, "DBG stage1 fail: nraw=%d < 4\n", nraw);
                continue;
            }
            if (dbg_this_limited < 5)
                fprintf(stderr, "DBG stage1 ok: nraw=%d\n", nraw);

            /* Stage 2: initial unconstrained WLS with raw pseudoranges.
             * The WLS clock state absorbs the 4-ms code period ambiguity as
             * part of the receiver clock bias, giving a rough position. */
            pvt_obs_t init_obs[MAX_SATS];
            int n_init = 0;
            for (int j = 0; j < nraw && n_init < MAX_SATS; j++) {
                init_obs[n_init].pr = raw_cands[j].raw_pr;
                init_obs[n_init].sv_x = raw_cands[j].sv_xyz[0];
                init_obs[n_init].sv_y = raw_cands[j].sv_xyz[1];
                init_obs[n_init].sv_z = raw_cands[j].sv_xyz[2];
                init_obs[n_init].sv_dt = 0.0;
                init_obs[n_init].var = 1.0;
                init_obs[n_init].is_galileo = false;
                n_init++;
            }

            if (n_init < 4) continue;

            /* Use sub-satellite point of first satellite as initial seed */
            double r0 = sqrt(raw_cands[0].sv_xyz[0]*raw_cands[0].sv_xyz[0] +
                             raw_cands[0].sv_xyz[1]*raw_cands[0].sv_xyz[1] +
                             raw_cands[0].sv_xyz[2]*raw_cands[0].sv_xyz[2]);
            if (r0 < 1e6) continue;
            double seed[3] = {raw_cands[0].sv_xyz[0] * 6371000.0 / r0,
                              raw_cands[0].sv_xyz[1] * 6371000.0 / r0,
                              raw_cands[0].sv_xyz[2] * 6371000.0 / r0};

            pvt_config_t init_cfg = PVT_CONFIG_DEFAULT;
            init_cfg.enable_alt_constraint = false;
            init_cfg.init_xyz = seed;
            init_cfg.max_iterations = 15;
            init_cfg.conv_tol_m = 1e-3;
            init_cfg.enable_raim = false;
            pvt_solution_t init_sol;
            if (pvt_wls_solve_ex(init_obs, n_init, &init_cfg, &init_sol) != 0 || !init_sol.valid)
                continue;

            double init_r = sqrt(init_sol.x*init_sol.x + init_sol.y*init_sol.y + init_sol.z*init_sol.z);
            if (init_r < 6e6 || init_r > 7e6) continue;

            /* Stage 3: final WLS with ambiguity resolved from initial position */
            double ref_pos[3] = {init_sol.x, init_sol.y, init_sol.z};
            pvt_obs_t final_obs[MAX_SATS];
            int n_final = 0;
            for (int j = 0; j < nraw && n_final < MAX_SATS; j++) {
                double dx = raw_cands[j].sv_xyz[0] - ref_pos[0];
                double dy = raw_cands[j].sv_xyz[1] - ref_pos[1];
                double dz = raw_cands[j].sv_xyz[2] - ref_pos[2];
                double sv_xyz[3] = {raw_cands[j].sv_xyz[0], raw_cands[j].sv_xyz[1], raw_cands[j].sv_xyz[2]};
                double sag = sagnac_range_correction(sv_xyz, ref_pos);
                double geom = sqrt(dx*dx + dy*dy + dz*dz) + sag;
                double n_p = round((geom - raw_cands[j].raw_pr) / (E1B_E1_CODE_PERIOD * 299792458.0));

                double t_tx_adj = raw_cands[j].t_tx - n_p * E1B_E1_CODE_PERIOD;
                double pr = 299792458.0 * (rx_tow - t_tx_adj);

                const E1B_Channel_t *c = &rx->chans[raw_cands[j].ch_idx];
                gal_satpos_t sp2;
                if (predict_galileo_satellite_position(t_tx_adj, c->prn, &c->nav.eph, &sp2) != 0)
                    continue;

                double snr = pow(10.0, fmax(20.0, c->meas.cn0) / 10.0);
                final_obs[n_final].pr = pr;
                final_obs[n_final].sv_x = sp2.X;
                final_obs[n_final].sv_y = sp2.Y;
                final_obs[n_final].sv_z = sp2.Z;
                final_obs[n_final].sv_dt = 0.0;
                final_obs[n_final].var = fmax(1.0, 1e7 / snr);
                final_obs[n_final].is_galileo = false;
                n_final++;
            }

            if (n_final >= 4) {
                pvt_config_t cfg = PVT_CONFIG_DEFAULT;
                cfg.enable_alt_constraint = true;
                cfg.target_alt_m = 100.0;
                cfg.alt_sigma_m = 0.5;
                cfg.init_xyz = ref_pos;
                cfg.max_iterations = 15;
                cfg.conv_tol_m = 1e-4;
                pvt_solution_t sol;
                if (pvt_wls_solve_ex(final_obs, n_final, &cfg, &sol) == 0 && sol.valid) {
                    e1b_output_nmea(&sol, rx_tow, stdout);
                    s_1hz_anchor_ecef[0] = sol.x;
                    s_1hz_anchor_ecef[1] = sol.y;
                    s_1hz_anchor_ecef[2] = sol.z;
                    s_1hz_anchor_init = true;
                }
            }
        }

        /* Current period becomes the previous period for the next window. */
        memmove(rx->window, rx->window + n, (size_t)n * sizeof(Complex_f_t));
        k++;
    }
}


