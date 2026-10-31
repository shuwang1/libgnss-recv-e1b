/**
 * @file pvt_engine.h
 * @brief Real-Time Altitude-Constrained WLS PVT Engine for Galileo E1-B software receiver.
 *
 * Integrates European GNSS Service Centre (GSC) Galileo XML Almanac Keplerian orbit propagation
 * with Weighted Least Squares (WLS) single-point positioning, Sagnac Earth rotation compensation,
 * and ellipsoidal surface altitude constraints.
 *
 * Copyright (c) 2019-2026 Shu Wang. All rights reserved.
 * PROPRIETARY AND CONFIDENTIAL. Use is subject to license terms.
 */

#ifndef E1B_PVT_ENGINE_H
#define E1B_PVT_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "receiver.h"
#include "galileo_almanac.h"
#include "pvt_solver.h"
#include "hatch_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double lat_deg;               /**< Geodetic latitude in degrees */
    double lon_deg;               /**< Geodetic longitude in degrees */
    double alt_m;                 /**< Ellipsoidal height in meters */
    double ecef[3];               /**< Cartesian ECEF [X, Y, Z] position in meters */
    double clk_bias_s;            /**< Receiver clock bias in seconds */
    double pdop;                  /**< Position dilution of precision */
    double hdop;                  /**< Horizontal dilution of precision */
    double vdop;                  /**< Vertical dilution of precision */
    int num_sats;                 /**< Number of satellites in fix */
    int sats_used[MAX_SATS];      /**< PRNs of satellites used */
    double tow_s;                 /**< Reference GST Time of Week */
    bool valid;                   /**< Convergence validity flag */
} e1b_pvt_fix_t;

typedef struct {
    galileo_almanac_t alm;
    bool alm_loaded;
    bool enable_alt_constraint;
    double target_alt_m;
    double alt_sigma_m;
    double anchor_ecef[3];
    bool has_anchor_ecef;
    e1b_pvt_fix_t last_fix;
    unsigned long fix_count;
    double approx_rx_tow;
    gnss_hatch_bank_t hatch_bank; /**< Dual-gate carrier-smoothed code (Hatch filter) bank */
} e1b_pvt_engine_t;

/**
 * @brief Initialize the PVT engine context.
 */
int e1b_pvt_engine_init(e1b_pvt_engine_t *engine);

/**
 * @brief Load Galileo XML almanac from local file path.
 */
int e1b_pvt_engine_load_almanac(e1b_pvt_engine_t *engine, const char *almanac_path);

/**
 * @brief Download latest Galileo XML almanac from official GSC repository and cache it.
 */
int e1b_pvt_engine_download_almanac(e1b_pvt_engine_t *engine);

/**
 * @brief Configure altitude constraint pseudo-observation.
 */
void e1b_pvt_engine_set_alt_constraint(e1b_pvt_engine_t *engine, bool enable, double target_alt_m);

/**
 * @brief Solve for receiver position at current epoch across all tracking channels.
 *
 * @param[in,out] engine   Pointer to PVT engine context.
 * @param[in]     rx       Pointer to active e1b_receiver_t.
 * @param[out]    out_fix  Optional pointer receiving the fix result.
 * @return 0 on success (converged fix), -1 otherwise.
 */
int e1b_pvt_engine_solve_epoch(
    e1b_pvt_engine_t *engine,
    const e1b_receiver_t *rx,
    e1b_pvt_fix_t *out_fix);

#ifdef __cplusplus
}
#endif

#endif /* E1B_PVT_ENGINE_H */
