#include "pseudorange.h"
#include <math.h>

#define C_LIGHT 299792458.0
#define OMEGA_E 7.2921151467e-5

/* Stub for computing satellite position from ephemeris.
 * In a complete port, this uses the exact ICD equations. */
static void compute_sv_pos(const ephem_t *eph, double t_tx, double *x, double *y, double *z, double *dt)
{
    /* Simplified / placeholder for actual orbit solver */
    double tk = t_tx - eph->toe.sec;
    if (tk > 302400.0) tk -= 604800.0;
    else if (tk < -302400.0) tk += 604800.0;

    double n0 = sqrt(3.986005e14 / (eph->A * eph->A * eph->A));
    double n = n0 + eph->deltan;
    double Mk = eph->M0 + n * tk;
    
    /* Iteratively solve Kepler's equation for E */
    double Ek = Mk, Ek_old;
    for (int i = 0; i < 10; i++) {
        Ek_old = Ek;
        Ek = Mk + eph->ecc * sin(Ek_old);
        if (fabs(Ek - Ek_old) < 1e-12) break;
    }

    double vk = atan2(sqrt(1.0 - eph->ecc * eph->ecc) * sin(Ek), cos(Ek) - eph->ecc);
    double phik = vk + eph->aop;
    
    double duk = eph->cuc * cos(2.0 * phik) + eph->cus * sin(2.0 * phik);
    double drk = eph->crc * cos(2.0 * phik) + eph->crs * sin(2.0 * phik);
    double dik = eph->cic * cos(2.0 * phik) + eph->cis * sin(2.0 * phik);
    
    double uk = phik + duk;
    double rk = eph->A * (1.0 - eph->ecc * cos(Ek)) + drk;
    double ik = eph->inc0 + dik + eph->idot * tk;
    
    double xk = rk * cos(uk);
    double yk = rk * sin(uk);
    
    double Omegak = eph->OMG0 + (eph->OMGd - OMEGA_E) * tk - OMEGA_E * eph->toe.sec;
    
    *x = xk * cos(Omegak) - yk * cos(ik) * sin(Omegak);
    *y = xk * sin(Omegak) + yk * cos(ik) * cos(Omegak);
    *z = yk * sin(ik);
    
    /* Clock correction */
    double t_c = t_tx - eph->toc.sec;
    if (t_c > 302400.0) t_c -= 604800.0;
    else if (t_c < -302400.0) t_c += 604800.0;
    
    *dt = eph->af[0] + eph->af[1] * t_c + eph->af[2] * t_c * t_c;
    /* Relativistic correction */
    *dt -= 4.442807633e-10 * eph->ecc * sqrt(eph->A) * sin(Ek);
    /* Group delay */
    *dt -= eph->tgd[0];
}

int e1b_compute_pseudoranges(const e1b_channel_t *chans, int num_chans, double current_tow, pvt_obs_t *obs)
{
    int valid_obs = 0;
    for (int i = 0; i < num_chans; i++) {
        const e1b_channel_t *c = &chans[i];
        if (!e1b_channel_is_tracking(c)) continue;
        if (!e1b_ephemeris_is_valid(&c->nav.eph)) continue;
        if (!c->nav.has_anchor) continue;

        /* Transmit time (t_tx) calculation (anchor aligned as per dll-group-delay.md) */
        double t_tx = c->nav.anchor_tow_sec + (c->meas.trk_phase - c->nav.anchor_trk_phase) - c->meas.code_off_sec;
        double pr = (current_tow - t_tx) * C_LIGHT;

        /* Wrap around if needed */
        if (pr < 0) pr += 604800.0 * C_LIGHT;
        else if (pr > 604800.0 * C_LIGHT) pr -= 604800.0 * C_LIGHT;

        double sv_x, sv_y, sv_z, sv_dt;
        compute_sv_pos(&c->nav.eph, t_tx, &sv_x, &sv_y, &sv_z, &sv_dt);

        obs[valid_obs].pr = pr;
        obs[valid_obs].sv_x = sv_x;
        obs[valid_obs].sv_y = sv_y;
        obs[valid_obs].sv_z = sv_z;
        obs[valid_obs].sv_dt = sv_dt;
        obs[valid_obs].var = 4.0; /* Default nominal variance */
        obs[valid_obs].is_galileo = true; /* E1B is Galileo */
        valid_obs++;
    }
    return valid_obs;
}
