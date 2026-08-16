#include "pseudorange.h"
#include "satellite_pvt.h"
#include <math.h>

#define C_LIGHT 299792458.0

int e1b_compute_pseudoranges(const E1B_Channel_t *chans, int num_chans, double current_tow, pvt_obs_t *obs)
{
    int valid_obs = 0;
    for (int i = 0; i < num_chans; i++) {
        const E1B_Channel_t *c = &chans[i];
        if (!e1b_channel_is_tracking(c)) continue;
        if (!e1b_ephemeris_is_valid(&c->nav.eph)) continue;
        if (!c->nav.has_anchor) continue;

        /* Transmit time (t_tx) calculation (anchor aligned as per dll-group-delay.md) */
        double t_tx = c->nav.anchor_tow_sec + (c->meas.trk_phase - c->nav.anchor_trk_phase) - c->meas.code_off_sec;
        double pr = (current_tow - t_tx) * C_LIGHT;

        /* Wrap around if needed */
        if (pr < 0) pr += 604800.0 * C_LIGHT;
        else if (pr > 604800.0 * C_LIGHT) pr -= 604800.0 * C_LIGHT;

        galtime_t g = { .week = c->nav.eph.toe.week, .sec = t_tx };
        double pos[3], vel[3], clk[2];
        predict_galileo_satellite_pvt(pos, vel, clk, &c->nav.eph, g);

        obs[valid_obs].pr = pr;
        obs[valid_obs].sv_x = pos[0];
        obs[valid_obs].sv_y = pos[1];
        obs[valid_obs].sv_z = pos[2];
        obs[valid_obs].sv_dt = clk[0];
        obs[valid_obs].var = 4.0; /* Default nominal variance */
        obs[valid_obs].is_galileo = true; /* E1B is Galileo */
        valid_obs++;
    }
    return valid_obs;
}

