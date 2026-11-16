/**
 * @file test_bgd_workaround.c
 * @brief F01-BGD local workaround regression tests.
 *
 * The shared Galileo propagator (libgnss-ephemeris, pinned) subtracts
 * tgd[1] = BGD(E1,E5b) from the satellite clock, but the Galileo OS SIS ICD
 * requires BGD(E1,E5a) = tgd[0] for single-frequency E1-B users. The shared
 * fix is deferred to the maintainer; the receiver works around it locally:
 *
 *   ephemeris path (e1b_statemachine.c): obs.sv_tgd = tgd[0] - tgd[1]
 *   almanac path   (pvt_engine.c):       obs.sv_tgd = tgd[0]
 *                  (the almanac clock carries no BGD at all)
 *
 * with the shared solver TGD path enabled (sv_dt_corrected = sv_dt - sv_tgd),
 * so the NET satellite clock correction is raw_clk - tgd[0] in both paths.
 *
 * These tests pin:
 *   1. the propagator's wrong-slot behaviour (the premise of the workaround),
 *   2. the workaround assembly algebra at 1e-12 s tolerance,
 *   3. the shared solver TGD branch end-to-end on synthetic ICD-consistent
 *      pseudoranges.
 */

#include "unity.h"
#include "pvt_solver.h"
#include "satellite_pvt.h"
#include "coordinates.h"
#include "range.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

static bool saved_tgd;
static bool saved_atmos;

void setUp(void)
{
    saved_tgd   = pvt_solver_get_enable_tgd();
    saved_atmos = pvt_solver_get_disable_atmos();
}

void tearDown(void)
{
    pvt_solver_set_enable_tgd(saved_tgd);
    pvt_solver_set_disable_atmos(saved_atmos);
}

/* Synthetic Galileo ephemeris with DISTINCT BGD slots (the bug only shows
 * when tgd[0] != tgd[1]). Orbit values mirror examples/e2etest.c. */
static void sample_eph(ephem_t *e)
{
    memset(e, 0, sizeof(*e));
    e->iode = 42;
    e->toe.sec = 36000; e->toc.sec = 36000;
    e->toe.week = 1234; e->toc.week = 1234;
    e->tow = 36030;
    e->sqrtA = sqrt(29600000.0); e->A = 29600000.0;
    e->ecc = 1.5e-4; e->inc0 = 0.96; e->M0 = 0.5;
    e->OMG0 = 0.3; e->aop = -1.0; e->OMGd = -5.0e-9; e->deltan = 2.6e-9;
    e->cuc = 1.0e-6; e->cus = 2.0e-6; e->crc = 110.0; e->crs = 50.0;
    e->cic = 1.0e-7; e->cis = -1.0e-7; e->idot = 1.0e-10;
    e->af[0] = 1.0e-4; e->af[1] = 1.0e-12; e->af[2] = 0.0;
    e->tgd[0] = 5.0e-9;    /* BGD(E1,E5a) — ICD-correct slot for E1-B */
    e->tgd[1] = -3.0e-9;   /* BGD(E1,E5b) — what the shared propagator uses */
}

/* Premise + workaround algebra on the ephemeris PVT path. */
void test_bgd_ephemeris_net_correction(void)
{
    ephem_t eph;
    sample_eph(&eph);

    const double t_tx = 36000.05;   /* 50 ms past toc: no week folding */
    gal_satpos_t satpos;
    TEST_ASSERT_EQUAL_INT(0, predict_galileo_satellite_position(t_tx, 12, &eph, &satpos));

    /* Independent raw clock reference: af polynomial at the propagator's
     * clock-corrected time + relativistic term (satpos.dtr). Replicates the
     * propagator's transmit-time estimate without using its clock output. */
    double dt0 = t_tx - eph.toc.sec;
    double clk_est = (eph.af[2] * dt0 + eph.af[1]) * dt0 + eph.af[0]
                   - (double)eph.tgd[1];
    double tk = (t_tx - clk_est) - eph.toc.sec;
    double raw_clk = eph.af[0] + tk * (eph.af[1] + tk * eph.af[2]) + satpos.dtr;

    /* Premise: the shared propagator subtracts the WRONG slot tgd[1].
     * If a future shared fix lands, this assertion fails and the local
     * workaround must be revisited — that is intentional. */
    TEST_ASSERT_DOUBLE_WITHIN(1e-15, raw_clk - (double)eph.tgd[1], satpos.clock_corr);

    /* Receiver-local workaround assembly (e1b_statemachine.c):
     * sv_tgd = tgd[0] - tgd[1]; solver applies sv_dt - sv_tgd. */
    double sv_tgd = (double)eph.tgd[0] - (double)eph.tgd[1];
    double net = satpos.clock_corr - sv_tgd;
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, raw_clk - (double)eph.tgd[0], net);

    /* Without the workaround the net correction keeps the wrong slot. */
    TEST_ASSERT_DOUBLE_WITHIN(1e-15, raw_clk - (double)eph.tgd[1], satpos.clock_corr);
    TEST_ASSERT_TRUE(fabs(net - satpos.clock_corr) > 1e-9);
}

/* End-to-end through the shared solver TGD branch: 5 Galileo SVs, synthetic
 * pseudoranges consistent with the ICD-correct clock raw_clk - tgd[0]. With
 * the workaround + TGD enabled the recovered receiver clock must equal the
 * truth; with TGD disabled the per-SV BGD difference leaks into the clock. */
void test_bgd_solver_tgd_end_to_end(void)
{
    const double c = 299792458.0;
    const double dt_rx = 1.0e-6;          /* true receiver clock bias (s) */
    const double R = 2.2e7;               /* SV range from receiver (m) */

    double llh[3] = { 48.137 * M_PI / 180.0, 11.575 * M_PI / 180.0, 520.0 };
    double rx[3];
    llh2xyz(rx, llh);

    /* Local up/east/north basis at the receiver (geocentric up is fine for
     * synthetic geometry). */
    double rn = sqrt(rx[0]*rx[0] + rx[1]*rx[1] + rx[2]*rx[2]);
    double up[3] = { rx[0]/rn, rx[1]/rn, rx[2]/rn };
    double east[3] = { -rx[1], rx[0], 0.0 };
    double en = sqrt(east[0]*east[0] + east[1]*east[1]);
    east[0] /= en; east[1] /= en;
    double north[3] = { up[1]*east[2] - up[2]*east[1],
                        up[2]*east[0] - up[0]*east[2],
                        up[0]*east[1] - up[1]*east[0] };

    pvt_obs_t obs[5];
    memset(obs, 0, sizeof(obs));
    for (int i = 0; i < 5; i++) {
        double dir[3];
        if (i == 0) {
            dir[0] = up[0]; dir[1] = up[1]; dir[2] = up[2];
        } else {
            /* 45 deg elevation, four azimuths */
            double a = (i - 1) * M_PI / 2.0;
            double h[3] = { cos(a)*east[0] + sin(a)*north[0],
                            cos(a)*east[1] + sin(a)*north[1],
                            cos(a)*east[2] + sin(a)*north[2] };
            double s = sqrt(0.5);
            dir[0] = s*up[0] + s*h[0];
            dir[1] = s*up[1] + s*h[1];
            dir[2] = s*up[2] + s*h[2];
        }
        double sv[3] = { rx[0] + R*dir[0], rx[1] + R*dir[1], rx[2] + R*dir[2] };
        double geom = R;

        double raw_clk = 1.0e-4 + i * 1.0e-5;
        double tgd0 = (i + 1) * 2.0e-9;    /* BGD(E1,E5a) */
        double tgd1 = -(i + 1) * 1.0e-9;   /* BGD(E1,E5b) */

        obs[i].sv_x = sv[0]; obs[i].sv_y = sv[1]; obs[i].sv_z = sv[2];
        /* What the shared propagator delivers (wrong slot subtracted): */
        obs[i].sv_dt = raw_clk - tgd1;
        /* Receiver-local workaround assembly: */
        obs[i].sv_tgd = tgd0 - tgd1;
        /* ICD-consistent measurement: net sv clock correction is raw-tgd0.
         * Include the Sagnac term the solver applies to the predicted range. */
        double sagnac = sagnac_range_correction(sv, rx);
        obs[i].pr = geom + sagnac + c * dt_rx - c * (raw_clk - tgd0);
        obs[i].var = 1.0;
        obs[i].is_galileo = true;
        obs[i].prn = (uint32_t)(i + 1);
    }

    pvt_config_t cfg = PVT_CONFIG_DEFAULT;
    double seed[3] = { rx[0] + 100.0, rx[1] - 80.0, rx[2] + 60.0 };
    cfg.init_xyz = seed;
    cfg.max_iterations = 15;
    cfg.conv_tol_m = 1e-4;

    pvt_solver_set_disable_atmos(true);   /* synthetic vacuum measurements */

    /* Workaround active: TGD enabled -> net correction raw_clk - tgd[0]. */
    pvt_solver_set_enable_tgd(true);
    pvt_solution_t sol_on;
    TEST_ASSERT_EQUAL_INT(0, pvt_wls_solve_ex(obs, 5, &cfg, &sol_on));
    TEST_ASSERT_TRUE(sol_on.valid);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, dt_rx, sol_on.dt);
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, rx[0], sol_on.x);
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, rx[1], sol_on.y);
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, rx[2], sol_on.z);

    /* TGD disabled: the tgd[0]-tgd[1] difference leaks into the clock state. */
    pvt_solver_set_enable_tgd(false);
    pvt_solution_t sol_off;
    TEST_ASSERT_EQUAL_INT(0, pvt_wls_solve_ex(obs, 5, &cfg, &sol_off));
    TEST_ASSERT_TRUE(sol_off.valid);
    TEST_ASSERT_TRUE(fabs(sol_off.dt - dt_rx) > 1e-9);
    TEST_ASSERT_TRUE(fabs(sol_off.dt - sol_on.dt) > 1e-9);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bgd_ephemeris_net_correction);
    RUN_TEST(test_bgd_solver_tgd_end_to_end);
    return UNITY_END();
}