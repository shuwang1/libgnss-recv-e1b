#include "unity.h"
#include "pvt_solver.h"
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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_pvt_solver_simple);
    RUN_TEST(test_pvt_solver_clock_bias);
    RUN_TEST(test_pvt_solver_isb);
    return UNITY_END();
}
