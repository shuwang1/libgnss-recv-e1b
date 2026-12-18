/*
 * e1b_pvt_fallback.c — Shared E1-B RAIM degraded-geometry fallback.
 *
 * Copyright 2026 Shu Wang. All rights reserved.
 */
#include "e1b_pvt_fallback.h"
#include "hatch_filter.h"

#include <math.h>
#include <string.h>

int e1b_pvt_raim_fallback_solve(const pvt_obs_t *stage2_obs, int num_obs,
                                const pvt_config_t *pvt_cfg,
                                const pvt_solution_t *pre_sol,
                                pvt_solution_t *sol,
                                pvt_solve_details_v2_t *det)
{
    if (!stage2_obs || num_obs <= 0 || num_obs > MAX_SATS ||
        !pvt_cfg || !pre_sol || !sol || !det) {
        return 0;
    }
    if (!pvt_cfg->enable_raim || sol->raim_excluded_count <= 0 ||
        !pre_sol->valid || !isfinite(pre_sol->pdop) || pre_sol->pdop <= 0.0 ||
        !isfinite(sol->pdop) || sol->pdop <= 1.5 * pre_sol->pdop) {
        return 0;
    }

    pvt_obs_t fallback_obs[MAX_SATS];
    memcpy(fallback_obs, stage2_obs, (size_t)num_obs * sizeof(fallback_obs[0]));
    if (pvt_cfg->hatch_bank) {
        for (int oi = 0; oi < num_obs; oi++) {
            if (fallback_obs[oi].prn == 0) continue;
            double wl = fallback_obs[oi].wavelength_m > 0.0
                      ? fallback_obs[oi].wavelength_m
                      : 299792458.0 / 1575.42e6;
            gnss_hatch_filter_t *hf = gnss_hatch_bank_get(
                pvt_cfg->hatch_bank, fallback_obs[oi].prn, wl);
            if (hf && hf->initialized &&
                hf->last_time_s == fallback_obs[oi].obs_time_s) {
                fallback_obs[oi].pr = hf->smoothed_pr;
                fallback_obs[oi].var = hf->smoothed_var;
            }
        }
    }
    pvt_config_t fallback_cfg = *pvt_cfg;
    fallback_cfg.enable_raim = false;
    fallback_cfg.hatch_bank = NULL;
    pvt_solution_t full_sol;
    memset(&full_sol, 0, sizeof(full_sol));
    pvt_solve_details_v2_t full_det;
    memset(&full_det, 0, sizeof(full_det));
    full_det.struct_size = (uint32_t)sizeof(full_det);
    full_det.abi_version = PVT_SOLVE_DETAILS_V2_ABI_VERSION;
    if (pvt_wls_solve_v2(fallback_obs, num_obs, &fallback_cfg,
                         &full_sol, &full_det) != 0 || !full_sol.valid) {
        return 0;
    }
    full_det.smoothing_applied = det->smoothing_applied;
    *sol = full_sol;
    *det = full_det;
    return 1;
}
