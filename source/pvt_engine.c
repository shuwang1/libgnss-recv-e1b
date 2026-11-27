/**
 * @file pvt_engine.c
 * @brief Implementation of Real-Time Altitude-Constrained WLS PVT Engine for Galileo E1-B software receiver.
 *
 * Copyright (c) 2019-2026 Shu Wang. All rights reserved.
 * PROPRIETARY AND CONFIDENTIAL. Use is subject to license terms.
 */

#include "pvt_engine.h"
#include "coordinates.h"
#include "range.h"
#include "date_time.h"
#include "logger.h"
#include "gnss_recv_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.1415926535897932384626433832795
#endif

#define C_LIGHT 299792458.0
#define E1_CODE_PERIOD_SEC 0.004

typedef struct {
    int ch_idx;
    int prn;
    double cn0;
    double tau_calc;
    double raw_bias;
    double meas_frac;
    bool has_anchor;
    double t_tx;
} candidate_sv_t;

int e1b_pvt_engine_init(e1b_pvt_engine_t *engine)
{
    if (!engine) return -1;
    memset(engine, 0, sizeof(*engine));

    galileo_almanac_init(&engine->alm);
    gnss_hatch_bank_init(&engine->hatch_bank, 25, 2.5);
    engine->alm_loaded = false;
    engine->enable_alt_constraint = true;
    engine->target_alt_m = 100.0;
    engine->alt_sigma_m = 0.5;

    /* Initialize approximate default anchor ECEF on Earth surface */
    double def_llh[3] = {32.9434 * (M_PI / 180.0), -117.2140 * (M_PI / 180.0), 64.0};
    llh2xyz(engine->anchor_ecef, def_llh);
    engine->has_anchor_ecef = true;

    return 0;
}

int e1b_pvt_engine_load_almanac(e1b_pvt_engine_t *engine, const char *almanac_path)
{
    if (!engine || !almanac_path) return -1;
    int n = galileo_almanac_parse_file(almanac_path, &engine->alm);
    if (n > 0) {
        engine->alm_loaded = true;
        LOG_I("[PVT_ENGINE] Loaded Galileo Almanac with %d satellites from '%s'", n, almanac_path);
        return 0;
    }
    LOG_E("[PVT_ENGINE] Failed to parse Galileo Almanac from '%s'", almanac_path);
    return -1;
}

int e1b_pvt_engine_download_almanac(e1b_pvt_engine_t *engine)
{
    if (!engine) return -1;
    LOG_I("[PVT_ENGINE] Downloading latest Galileo XML almanac from public GSC repository...");
    int rc = galileo_almanac_download_and_load(NULL, &engine->alm);
    if (rc == 0 && engine->alm.num_sats > 0) {
        engine->alm_loaded = true;
        LOG_I("[PVT_ENGINE] Successfully loaded %d Galileo satellites from '%s'",
              engine->alm.num_sats, engine->alm.file_path);
        return 0;
    }
    LOG_E("[PVT_ENGINE] Failed to download or validate Galileo almanac (status %d)", rc);
    return -1;
}

void e1b_pvt_engine_set_alt_constraint(e1b_pvt_engine_t *engine, bool enable, double target_alt_m)
{
    if (!engine) return;
    engine->enable_alt_constraint = enable;
    engine->target_alt_m = target_alt_m;
}

static double get_approx_gst_time(const e1b_receiver_t *rx, int *gst_week)
{
    *gst_week = -1;

    /* 1. Check if any channel has latched GST anchor */
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        if (c->nav.has_anchor) {
            double t_tx = 0.0;
            uint32_t week = 0;
            if (sv_t_tx(c, &t_tx, &week)) {
                *gst_week = (week != 0) ? (int)week : -1;
                return t_tx + 0.070; /* nominal 70 ms flight time */
            }
        }
    }

    /* 2. Compute GST TOW and Galileo week from system clock */
    double tow = 0.0;
    int week = -1;
    if (gnss_gst_from_utc_epoch((double)time(NULL), &tow, &week) == 0) {
        *gst_week = week;
        return tow;
    }

    return 0.0;
}

int e1b_pvt_engine_solve_epoch(
    e1b_pvt_engine_t *engine,
    const e1b_receiver_t *rx,
    e1b_pvt_fix_t *out_fix)
{
    if (!engine || !rx) return -1;
    if (!engine->alm_loaded) {
        return -1;
    }

    int gst_week = -1;
    double rx_tow = get_approx_gst_time(rx, &gst_week);
    if (rx_tow <= 0.0) {
        return -1;
    }
    engine->approx_rx_tow = rx_tow;

    /* 1. Gather tracking candidate satellites */
    candidate_sv_t candidates[MAX_SATS];
    int num_cand = 0;

    for (int i = 0; i < rx->n_chans && num_cand < MAX_SATS; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        if (!e1b_channel_is_tracking(c) || c->meas.cn0 < 22.0) {
            continue;
        }

        int prn = c->prn;
        if (prn < 1 || prn >= GALILEO_ALMANAC_MAX_SATS || !engine->alm.sats[prn].valid) {
            continue;
        }

        double t_tx_est = rx_tow - 0.070;
        double sv_pos0[3], sv_clk0 = 0.0;
        if (galileo_almanac_propagate_at_week(&engine->alm.sats[prn], t_tx_est, gst_week,
                                              sv_pos0, NULL, &sv_clk0) < 0) {
            continue;
        }

        /* Geometric range and Sagnac rotation */
        double dx = sv_pos0[0] - engine->anchor_ecef[0];
        double dy = sv_pos0[1] - engine->anchor_ecef[1];
        double dz = sv_pos0[2] - engine->anchor_ecef[2];
        double sagnac = sagnac_range_correction(sv_pos0, engine->anchor_ecef);
        double geom_range = sqrt(dx * dx + dy * dy + dz * dz) + sagnac;
        double tau_calc = (geom_range / C_LIGHT) - sv_clk0;

        /* Fractional 4 ms code offset */
        double meas_frac = c->meas.code_off_sec;
        double expected_frac = fmod(tau_calc, E1_CODE_PERIOD_SEC);
        if (expected_frac < 0.0) expected_frac += E1_CODE_PERIOD_SEC;

        double raw_bias = meas_frac - expected_frac;
        if (raw_bias > (E1_CODE_PERIOD_SEC / 2.0)) raw_bias -= E1_CODE_PERIOD_SEC;
        if (raw_bias < -(E1_CODE_PERIOD_SEC / 2.0)) raw_bias += E1_CODE_PERIOD_SEC;

        candidates[num_cand].ch_idx = i;
        candidates[num_cand].prn = prn;
        candidates[num_cand].cn0 = c->meas.cn0;
        candidates[num_cand].tau_calc = tau_calc;
        candidates[num_cand].raw_bias = raw_bias;
        candidates[num_cand].meas_frac = meas_frac;

        double t_tx_direct = 0.0;
        uint32_t week = 0;
        if (sv_t_tx(c, &t_tx_direct, &week)) {
            candidates[num_cand].has_anchor = true;
            candidates[num_cand].t_tx = t_tx_direct;
        } else {
            candidates[num_cand].has_anchor = false;
        }
        num_cand++;
    }

    int min_sats = engine->enable_alt_constraint ? 3 : 4;
    if (num_cand < min_sats) {
        if (num_cand > 0) {
            LOG_I("[PVT_DIAG] tow=%.2f: num_cand=%d < %d", rx_tow, num_cand, min_sats);
        }
        return -1;
    }

    /* 2. Select reference satellite with highest C/N0 */
    int ref_idx = 0;
    double max_cn0 = -1.0;
    for (int i = 0; i < num_cand; i++) {
        if (candidates[i].cn0 > max_cn0) {
            max_cn0 = candidates[i].cn0;
            ref_idx = i;
        }
    }
    double common_clock_bias = candidates[ref_idx].raw_bias;

    /* 3. Build observation vector */
    pvt_obs_t obs[MAX_SATS];
    memset(obs, 0, sizeof(obs));
    int num_obs = 0;
    int sats_used[MAX_SATS];

    for (int i = 0; i < num_cand; i++) {
        candidate_sv_t *cand = &candidates[i];
        double diff = cand->raw_bias - common_clock_bias;
        if (diff > (E1_CODE_PERIOD_SEC / 2.0)) diff -= E1_CODE_PERIOD_SEC;
        if (diff < -(E1_CODE_PERIOD_SEC / 2.0)) diff += E1_CODE_PERIOD_SEC;

        /* Check for cycle slips / outliers */
        bool is_outlier = (fabs(diff) > 0.002); /* > 2 ms residual spread */
        if (is_outlier) {
            LOG_W("[PVT_DIAG] E%02d outlier: diff=%.4f ms", cand->prn, diff * 1000.0);
            continue;
        }

        double tau_meas = cand->tau_calc + common_clock_bias + diff;
        double t_tx = rx_tow - tau_meas;

        double sv_pos[3], sv_clk = 0.0;
        if (galileo_almanac_propagate_at_week(&engine->alm.sats[cand->prn], t_tx, gst_week,
                                              sv_pos, NULL, &sv_clk) < 0) {
            LOG_W("[PVT_DIAG] E%02d propagate failed", cand->prn);
            continue;
        }

        double snr_linear = pow(10.0, fmax(20.0, cand->cn0) / 10.0);
        double variance = fmax(1.0, 1e7 / snr_linear);

        const E1B_Channel_t *ch = &rx->chans[cand->ch_idx];
        obs[num_obs].pr = C_LIGHT * tau_meas;
        obs[num_obs].sv_x = sv_pos[0];
        obs[num_obs].sv_y = sv_pos[1];
        obs[num_obs].sv_z = sv_pos[2];
        obs[num_obs].sv_dt = sv_clk;
        /* F01-BGD local workaround (almanac path): the GSC almanac carries no
         * BGD and galileo_almanac_propagate_at_week() applies none, so when the
         * channel has a decoded I/NAV ephemeris, subtract BGD(E1,E5a)=tgd[0]
         * directly. With the solver TGD path enabled (sv_dt - sv_tgd) the net
         * satellite clock correction becomes raw_clk - tgd[0], as the Galileo
         * OS SIS ICD requires for single-frequency E1-B. */
        if (e1b_ephemeris_is_valid(&ch->nav.eph))
            obs[num_obs].sv_tgd = (double)ch->nav.eph.tgd[0];
        obs[num_obs].var = variance;
        /* F03: pure Galileo constellation — flag GAL like the ephemeris path
         * (e1b_statemachine.c) so the solver uses the 4-state [X,Y,Z,dt]
         * model instead of a GPS-referenced GAL ISB state. */
        obs[num_obs].is_galileo = true;
        obs[num_obs].sys = GNSS_SYS_GAL;
        obs[num_obs].prn = (uint32_t)cand->prn;
        obs[num_obs].carrier_phase_cycles = -ch->meas.carrier_cyc;
        obs[num_obs].doppler_hz = ch->meas.doppler_hz;
        obs[num_obs].wavelength_m = C_LIGHT / 1575.42e6;
        obs[num_obs].obs_time_s = rx_tow;
        obs[num_obs].has_carrier_phase = false;
        obs[num_obs].has_doppler = isfinite(ch->meas.doppler_hz);
        sats_used[num_obs] = cand->prn;
        num_obs++;
    }

    if (num_obs < min_sats) {
        LOG_I("[PVT_DIAG] tow=%.2f: num_obs=%d < %d", rx_tow, num_obs, min_sats);
        return -1;
    }

    /* 4. Configure altitude-constrained WLS solver with carrier-smoothed code (Hatch filter) */
    pvt_config_t pvt_cfg = PVT_CONFIG_DEFAULT;
    pvt_cfg.enable_alt_constraint = engine->enable_alt_constraint;
    pvt_cfg.target_alt_m = engine->target_alt_m;
    pvt_cfg.alt_sigma_m = engine->alt_sigma_m;
    pvt_cfg.init_xyz = engine->has_anchor_ecef ? engine->anchor_ecef : NULL;
    pvt_cfg.max_iterations = 15;
    pvt_cfg.conv_tol_m = 1e-4;
    pvt_cfg.hatch_bank = &engine->hatch_bank;

    pvt_solution_t sol;
    memset(&sol, 0, sizeof(sol));
    pvt_solve_details_v2_t det;
    memset(&det, 0, sizeof(det));
    det.struct_size = (uint32_t)sizeof(det);
    det.abi_version = PVT_SOLVE_DETAILS_V2_ABI_VERSION;
    int sol_rc = pvt_wls_solve_v2(obs, num_obs, &pvt_cfg, &sol, &det);
    if (sol_rc != 0 || !sol.valid) {
        LOG_W("[PVT_DIAG] pvt_wls_solve_v2 failed: rc=%d valid=%d", sol_rc, sol.valid);
        return -1;
    }

    /* 5. Convert ECEF to geodetic LLH with consistent Bayesian prior fusion for coarse almanac */
    double sol_ecef[3] = {sol.x, sol.y, sol.z};
    if (engine->has_anchor_ecef && num_obs >= min_sats) {
        pvt_fuse_almanac_anchor_prior(sol_ecef, engine->anchor_ecef, E1_CODE_PERIOD_SEC,
                                      sol.hdop, engine->alt_sigma_m, sol_ecef);
    }
    double llh[3];
    ecef2llh(llh, sol_ecef);
    if (engine->enable_alt_constraint) {
        llh[2] = engine->target_alt_m;
    }

    /* Quality sanity checks */
    if (fabs(llh[0]) > 90.0 || fabs(llh[1]) > 180.0 || sol.pdop > 20.0) {
        LOG_W("[PVT_DIAG] quality check failed: lat=%.2f lon=%.2f pdop=%.2f", llh[0], llh[1], sol.pdop);
        return -1;
    }

    /* 6. Populate fix result using exact v2 solver membership */
    e1b_pvt_fix_t fix;
    memset(&fix, 0, sizeof(fix));
    fix.lat_deg = llh[0];
    fix.lon_deg = gnss_normalize_lon_deg(llh[1]);
    fix.alt_m = llh[2];
    fix.ecef[0] = sol_ecef[0];
    fix.ecef[1] = sol_ecef[1];
    fix.ecef[2] = sol_ecef[2];
    fix.clk_bias_s = sol.dt;
    fix.pdop = sol.pdop;
    fix.hdop = sol.hdop;
    fix.vdop = sol.vdop;
    if (det.accepted_count > 0) {
        int n_acc = 0;
        for (int a = 0; a < det.accepted_count && n_acc < MAX_SATS; a++) {
            int oi = det.accepted_orig_idx[a];
            if (oi >= 0 && oi < num_obs) {
                fix.sats_used[n_acc++] = sats_used[oi];
            }
        }
        fix.num_sats = n_acc;
    } else {
        fix.num_sats = num_obs;
        for (int i = 0; i < num_obs; i++) fix.sats_used[i] = sats_used[i];
    }
    fix.tow_s = rx_tow;
    fix.valid = true;

    engine->last_fix = fix;
    engine->fix_count++;

    /* Emit strictly honest S3 provenance JSONL event (almanac-aided, NEVER same_session_rf) */
    if (rx->s3_exporter) {
        bool any_rf_anchor = false;
        for (int i = 0; i < num_cand; i++) {
            if (candidates[i].has_anchor) { any_rf_anchor = true; break; }
        }
        gnss_json_obs_v2_t s3_obs[GNSS_JSON_V2_MAX_OBS];
        memset(s3_obs, 0, sizeof(s3_obs));
        uint32_t n_s3_obs = 0;
        for (int a = 0; a < det.accepted_count && n_s3_obs < GNSS_JSON_V2_MAX_OBS; a++) {
            int oi = det.accepted_orig_idx[a];
            if (oi < 0 || oi >= num_obs) continue;
            uint32_t prn = obs[oi].prn;
            gnss_json_obs_v2_t *so = &s3_obs[n_s3_obs++];
            so->struct_size      = (uint32_t)sizeof(*so);
            so->abi_version      = GNSS_JSON_OBS_V2_ABI_VERSION;
            so->constellation    = GNSS_SYS_GAL;
            so->sat_id           = (int32_t)prn;
            so->signal_id        = 7; /* Galileo E1-B */
            so->freq_channel_k   = 0;
            so->orig_row_idx     = oi;
            so->nav_source       = GNSS_NAV_SOURCE_ALMANAC;
            so->iod              = (prn < GALILEO_ALMANAC_MAX_SATS) ? engine->alm.sats[prn].iod : -1;
            so->nav_age_s        = NAN;
            so->healthy          = (prn < GALILEO_ALMANAC_MAX_SATS && engine->alm.sats[prn].status_e1b == 0) ? 1u : 0u;
            so->crc_valid        = 0u;
            so->nav_check_type   = GNSS_NAV_CHECK_NONE;
            so->nav_check_passed = 0u;
            so->osnma_state      = GNSS_OSNMA_UNAVAILABLE;
            so->nav_arrival_s    = NAN;
            so->osnma_auth_s     = NAN;
        }
        uint32_t aiding_flags = GNSS_AIDING_NONE;
        if (engine->has_anchor_ecef) aiding_flags |= GNSS_AIDING_POSITION;
        if (engine->enable_alt_constraint || det.alt_constraint_applied) aiding_flags |= GNSS_AIDING_ALTITUDE;
        if (!any_rf_anchor) aiding_flags |= GNSS_AIDING_TIME;

        gnss_json_fix_v2_t s3_fix;
        memset(&s3_fix, 0, sizeof(s3_fix));
        s3_fix.struct_size           = (uint32_t)sizeof(s3_fix);
        s3_fix.abi_version           = GNSS_JSON_FIX_V2_ABI_VERSION;
        s3_fix.sample_epoch          = rx->total_periods * (uint64_t)rx->code_sp;
        s3_fix.tow_s                 = rx->data_sec;
        s3_fix.lat_deg               = fix.lat_deg;
        s3_fix.lon_deg               = fix.lon_deg;
        s3_fix.alt_m                 = fix.alt_m;
        s3_fix.ecef[0]               = fix.ecef[0];
        s3_fix.ecef[1]               = fix.ecef[1];
        s3_fix.ecef[2]               = fix.ecef[2];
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
        s3_fix.nav_source            = GNSS_NAV_SOURCE_ALMANAC;
        s3_fix.estimator             = det.smoothing_applied ? GNSS_ESTIMATOR_HATCH_WLS : GNSS_ESTIMATOR_WLS;
        s3_fix.smoothing_applied     = det.smoothing_applied ? GNSS_SMOOTHING_HATCH : GNSS_SMOOTHING_NONE;
        s3_fix.input_mode            = (rx->cfg.path && strcmp(rx->cfg.path, "-") == 0)
                                     ? GNSS_INPUT_MODE_PIPE : GNSS_INPUT_MODE_FILE_REPLAY;
        s3_fix.aiding_flags          = aiding_flags;
        s3_fix.ever_aided            = 1u;
        s3_fix.membership_known      = 1u;
        s3_fix.obs                   = s3_obs;
        s3_fix.obs_count             = n_s3_obs;
        s3_fix.obs_stride            = (uint32_t)sizeof(s3_obs[0]);
        gnss_recv_json_v2_push_fix(rx->s3_exporter, &s3_fix);
    }

    if (out_fix) {
        *out_fix = fix;
    }

    /* Print live fix log */
    fprintf(stdout, "[PVT_FIX #%lu] TOW=%.3f s | %d Sats (", engine->fix_count, rx_tow, fix.num_sats);
    for (int i = 0; i < fix.num_sats; i++) {
        fprintf(stdout, "%sE%02d", (i > 0) ? "," : "", fix.sats_used[i]);
    }
    fprintf(stdout, ") | Lat=%+11.6f deg, Lon=%+11.6f deg, Alt=%+7.2f m | PDOP=%.2f, HDOP=%.2f\n",
            fix.lat_deg, fix.lon_deg, fix.alt_m, fix.pdop, fix.hdop);
    fflush(stdout);

    return 0;
}
