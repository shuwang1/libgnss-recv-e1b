#include "unity.h"
#include "pvt_solver.h"
#include "hatch_filter.h"
#include "../source/e1b_pvt_fallback.h"
#include <math.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void test_pvt_solver_simple(void)
{
    /* Test with 4 satellites forming a simple tetrahedron geometry. 
     * Receiver is exactly at (0, 0, 0).
     * dt = 0, ISB = 0.
     */
    pvt_obs_t obs[4];
    memset(obs, 0, sizeof(obs));
    for (int i = 0; i < 4; i++) {
        obs[i].sv_dt = 0;
        obs[i].var = 1.0;
        obs[i].is_galileo = false;
    }
    
    double R = 20000000.0; /* 20,000 km */
    
    obs[0].sv_x = R; obs[0].sv_y = 0; obs[0].sv_z = 0;
    obs[1].sv_x = 0; obs[1].sv_y = R; obs[1].sv_z = 0;
    obs[2].sv_x = 0; obs[2].sv_y = 0; obs[2].sv_z = R;
    /* 4th satellite in negative octant to enclose the origin */
    obs[3].sv_x = -R/sqrt(3); obs[3].sv_y = -R/sqrt(3); obs[3].sv_z = -R/sqrt(3);

    for (int i = 0; i < 4; i++) {
        double r = sqrt(obs[i].sv_x*obs[i].sv_x + obs[i].sv_y*obs[i].sv_y + obs[i].sv_z*obs[i].sv_z);
        obs[i].pr = r;
    }

    pvt_solution_t sol;
    int ret = pvt_wls_solve(obs, 4, &sol);
    
    TEST_ASSERT_EQUAL_INT(0, ret);
    TEST_ASSERT_TRUE(sol.valid);
    
    TEST_ASSERT_TRUE(fabs(sol.x) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.y) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.z) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.dt) < 1e-8);
}

void test_pvt_solver_clock_bias(void)
{
    pvt_obs_t obs[4];
    memset(obs, 0, sizeof(obs));
    double R = 20000000.0; /* 20,000 km */
    double c_dt = 300000.0; /* 1 ms clock bias = 300 km */
    
    obs[0].sv_x = R; obs[0].sv_y = 0; obs[0].sv_z = 0;
    obs[1].sv_x = 0; obs[1].sv_y = R; obs[1].sv_z = 0;
    obs[2].sv_x = 0; obs[2].sv_y = 0; obs[2].sv_z = R;
    obs[3].sv_x = -R/sqrt(3); obs[3].sv_y = -R/sqrt(3); obs[3].sv_z = -R/sqrt(3);

    for (int i = 0; i < 4; i++) {
        double r = sqrt(obs[i].sv_x*obs[i].sv_x + obs[i].sv_y*obs[i].sv_y + obs[i].sv_z*obs[i].sv_z);
        obs[i].pr = r + c_dt;
        obs[i].sv_dt = 0;
        obs[i].var = 1.0;
        obs[i].is_galileo = false;
    }

    pvt_solution_t sol;
    int ret = pvt_wls_solve(obs, 4, &sol);
    
    TEST_ASSERT_EQUAL_INT(0, ret);
    TEST_ASSERT_TRUE(sol.valid);
    
    TEST_ASSERT_TRUE(fabs(sol.x) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.y) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.z) < 1.0);
    
    double dt_actual = c_dt / 299792458.0;
    TEST_ASSERT_TRUE(fabs(sol.dt - dt_actual) < 1e-8);
}

void test_pvt_solver_isb(void)
{
    pvt_obs_t obs[5];
    memset(obs, 0, sizeof(obs));
    double R = 20000000.0;
    double c_dt = 300000.0; /* 1 ms clock bias = 300 km */
    double c_isb = 150000.0; /* 0.5 ms ISB for Galileo = 150 km */
    
    /* 3 GPS satellites */
    obs[0].sv_x = R; obs[0].sv_y = 0; obs[0].sv_z = 0; obs[0].is_galileo = false;
    obs[1].sv_x = 0; obs[1].sv_y = R; obs[1].sv_z = 0; obs[1].is_galileo = false;
    obs[2].sv_x = 0; obs[2].sv_y = 0; obs[2].sv_z = R; obs[2].is_galileo = false;
    /* 2 Galileo satellites */
    obs[3].sv_x = -R/sqrt(3); obs[3].sv_y = -R/sqrt(3); obs[3].sv_z = -R/sqrt(3); obs[3].is_galileo = true;
    obs[4].sv_x = R/sqrt(3); obs[4].sv_y = -R/sqrt(3); obs[4].sv_z = -R/sqrt(3); obs[4].is_galileo = true;

    for (int i = 0; i < 5; i++) {
        double r = sqrt(obs[i].sv_x*obs[i].sv_x + obs[i].sv_y*obs[i].sv_y + obs[i].sv_z*obs[i].sv_z);
        obs[i].pr = r + c_dt + (obs[i].is_galileo ? c_isb : 0);
        obs[i].sv_dt = 0;
        obs[i].var = 1.0;
    }

    pvt_solution_t sol;
    int ret = pvt_wls_solve(obs, 5, &sol);
    
    TEST_ASSERT_EQUAL_INT(0, ret);
    TEST_ASSERT_TRUE(sol.valid);
    
    TEST_ASSERT_TRUE(fabs(sol.x) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.y) < 1.0);
    TEST_ASSERT_TRUE(fabs(sol.z) < 1.0);
    
    double dt_actual = c_dt / 299792458.0;
    double isb_actual = c_isb / 299792458.0;
    TEST_ASSERT_TRUE(fabs(sol.dt - dt_actual) < 1e-8);
    TEST_ASSERT_TRUE(fabs(sol.isb - isb_actual) < 1e-8);
}


void test_raim_degraded_pdop_fallback_no_double_hatch(void)
{
    const double R = 20000000.0;
    pvt_obs_t obs[6];
    memset(obs, 0, sizeof(obs));
    const double coords[6][3] = {
        {0.0, 0.0, R},
        {R, 0.0, R * 0.10},
        {-R, 0.0, R * 0.20},
        {0.0, R, R * 0.30},
        {0.0, -R, R * 0.40},
        {R * 0.7071, R * 0.7071, R * 0.45},
    };
    const double wavelength = 299792458.0 / 1575.42e6;
    for (int i = 0; i < 6; i++) {
        obs[i].sv_x = coords[i][0];
        obs[i].sv_y = coords[i][1];
        obs[i].sv_z = coords[i][2];
        obs[i].var = 1.0;
        obs[i].prn = (uint32_t)(i + 1);
        obs[i].obs_time_s = 100.0;
        obs[i].carrier_phase_cycles = 0.0;
        obs[i].has_carrier_phase = true;
        obs[i].wavelength_m = wavelength;
        obs[i].pr = sqrt(obs[i].sv_x * obs[i].sv_x +
                         obs[i].sv_y * obs[i].sv_y +
                         obs[i].sv_z * obs[i].sv_z);
    }
    obs[0].pr += 500.0;

    pvt_config_t pre_cfg = PVT_CONFIG_DEFAULT;
    pre_cfg.enable_raim = false;
    pre_cfg.max_iterations = 20;
    pvt_solution_t pre_sol;
    memset(&pre_sol, 0, sizeof(pre_sol));
    TEST_ASSERT_EQUAL_INT(0, pvt_wls_solve_v2(obs, 6, &pre_cfg, &pre_sol, NULL));
    TEST_ASSERT_TRUE(pre_sol.valid);

    gnss_hatch_bank_t bank;
    gnss_hatch_bank_init(&bank, 25, 2.5);
    double seed[3] = { pre_sol.x, pre_sol.y, pre_sol.z };
    pvt_config_t cfg = PVT_CONFIG_DEFAULT;
    cfg.init_xyz = seed;
    cfg.max_iterations = 20;
    cfg.enable_raim = true;
    cfg.hatch_bank = &bank;
    pvt_solution_t sol;
    memset(&sol, 0, sizeof(sol));
    pvt_solve_details_v2_t det;
    memset(&det, 0, sizeof(det));
    det.struct_size = (uint32_t)sizeof(det);
    det.abi_version = PVT_SOLVE_DETAILS_V2_ABI_VERSION;
    TEST_ASSERT_EQUAL_INT(0, pvt_wls_solve_v2(obs, 6, &cfg, &sol, &det));
    TEST_ASSERT_TRUE(sol.valid);
    TEST_ASSERT_EQUAL_INT(1, sol.raim_excluded_count);
    TEST_ASSERT_TRUE(sol.pdop > 1.5 * pre_sol.pdop);
    TEST_ASSERT_EQUAL_UINT8(1u, det.smoothing_applied);

    gnss_hatch_bank_t bank_before = bank;
    TEST_ASSERT_EQUAL_INT(1, e1b_pvt_raim_fallback_solve(
        obs, 6, &cfg, &pre_sol, &sol, &det));
    TEST_ASSERT_TRUE(sol.valid);
    TEST_ASSERT_EQUAL_INT(0, sol.raim_excluded_count);
    TEST_ASSERT_TRUE(sol.pdop <= 1.5 * pre_sol.pdop);
    TEST_ASSERT_EQUAL_UINT8(1u, det.smoothing_applied);
    TEST_ASSERT_EQUAL_MEMORY(&bank_before, &bank, sizeof(bank));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_pvt_solver_simple);
    RUN_TEST(test_pvt_solver_clock_bias);
    RUN_TEST(test_pvt_solver_isb);
    RUN_TEST(test_raim_degraded_pdop_fallback_no_double_hatch);
    return UNITY_END();
}
