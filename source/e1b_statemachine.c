#include "receiver.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "pvt_solver.h"
#include "output.h"
#include "satellite_pvt.h"
#include "pvt_engine.h"

int e1b_receiver_init(e1b_receiver_t *rx, const e1b_receiver_config_t *cfg)
{
    memset(rx, 0, sizeof(*rx));
    rx->cfg = *cfg;
    if (e1b_recording_open(&rx->rec, cfg->path, cfg->fmt, cfg->fs) != 0)
        return -1;

    rx->code_sp = (int)llround(cfg->fs * E1B_E1_CODE_PERIOD);
    rx->n_chans = cfg->n_prns;
    rx->chans = (E1B_Channel_t *)calloc((size_t)rx->n_chans, sizeof(E1B_Channel_t));
    if (!rx->chans) return -1;
    for (int i = 0; i < rx->n_chans; i++) {
        if (e1b_channel_init(&rx->chans[i], cfg->prns[i], cfg->fs, cfg->fi,
                            cfg->invert_spectrum, cfg->verbose) != 0)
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

        /* Run PVT solver at 1 Hz */
        if (k % (int)llround(1.0 / E1B_E1_CODE_PERIOD) == 0) {
            pvt_obs_t obs[MAX_SATS];
            int num_obs = 0;
            double tow_ref = 0.0;
            for (int i = 0; i < rx->n_chans; i++) {
                const E1B_Channel_t *c = &rx->chans[i];
                if (!e1b_channel_is_tracking(c) || !e1b_ephemeris_is_valid(&c->nav.eph)) continue;
                double t_tx = 0.0; uint32_t week = 0;
                if (!sv_t_tx(c, &t_tx, &week)) continue;
                if (num_obs == 0 || t_tx < tow_ref) tow_ref = t_tx;
                num_obs++;
            }
            if (num_obs >= 4) {
                double t_rx = tow_ref + 0.070; // 70 ms nominal time of flight
                num_obs = 0;
                for (int i = 0; i < rx->n_chans && num_obs < MAX_SATS; i++) {
                    const E1B_Channel_t *c = &rx->chans[i];
                    if (!e1b_channel_is_tracking(c) || !e1b_ephemeris_is_valid(&c->nav.eph)) continue;
                    double t_tx = 0.0; uint32_t week = 0;
                    if (!sv_t_tx(c, &t_tx, &week)) continue;

                    gal_satpos_t satpos;
                    if (predict_galileo_satellite_position(t_tx, c->prn, &c->nav.eph, &satpos) != 0) continue;

                    obs[num_obs].pr = (t_rx - t_tx) * 299792458.0;
                    obs[num_obs].sv_x = satpos.X;
                    obs[num_obs].sv_y = satpos.Y;
                    obs[num_obs].sv_z = satpos.Z;
                    obs[num_obs].sv_dt = satpos.clock_corr;
                    obs[num_obs].var = 1.0;
                    obs[num_obs].is_galileo = true;
                    num_obs++;
                }

                if (num_obs >= 4) {
                    pvt_solution_t sol;
                    if (pvt_wls_solve(obs, num_obs, &sol) == 0 && sol.valid) {
                        e1b_output_nmea(&sol, t_rx, stdout);
                    }
                }
            }
        }

        /* Current period becomes the previous period for the next window. */
        memmove(rx->window, rx->window + n, (size_t)n * sizeof(Complex_f_t));
        k++;
    }
}


