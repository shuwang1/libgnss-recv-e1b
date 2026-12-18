/*
 * e1b_pvt_fallback.h — Shared E1-B RAIM degraded-geometry fallback.
 *
 * Copyright 2026 Shu Wang. All rights reserved.
 */
#ifndef E1B_PVT_FALLBACK_H
#define E1B_PVT_FALLBACK_H

#include "pvt_solver.h"

#ifdef __cplusplus
extern "C" {
#endif

/* If RAIM FDE excluded satellites and the resulting subset PDOP is much worse
 * than the all-in-view Stage-1 geometry, re-solve the full observation set
 * without exclusions using Hatch values already updated by the first solve.
 * Returns 1 when the fallback was applied, 0 otherwise. */
int e1b_pvt_raim_fallback_solve(const pvt_obs_t *stage2_obs, int num_obs,
                                const pvt_config_t *pvt_cfg,
                                const pvt_solution_t *pre_sol,
                                pvt_solution_t *sol,
                                pvt_solve_details_v2_t *det);

#ifdef __cplusplus
}
#endif

#endif /* E1B_PVT_FALLBACK_H */
