#include "receiver.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "pvt_solver.h"
#include "output.h"
#include "satellite_pvt.h"

int e1b_receiver_init(e1b_receiver_t *rx, const e1b_receiver_config_t *cfg)
{
    memset(rx, 0, sizeof(*rx));
    rx->cfg = *cfg;
    if (e1b_recording_open(&rx->rec, cfg->path, cfg->fmt, cfg->fs) != 0)
        return -1;

    rx->code_sp = (int)llround(cfg->fs * E1B_E1_CODE_PERIOD);
    rx->n_chans = cfg->n_prns;
    rx->chans = (e1b_channel_t *)calloc((size_t)rx->n_chans, sizeof(e1b_channel_t));
    if (!rx->chans) return -1;
    for (int i = 0; i < rx->n_chans; i++) {
        if (e1b_channel_init(&rx->chans[i], cfg->prns[i], cfg->fs, cfg->fi,
                            cfg->invert_spectrum, cfg->verbose) != 0)
            return -1;
    }
    rx->window = (e1b_cf_t *)malloc((size_t)2 * rx->code_sp * sizeof(e1b_cf_t));
    if (!rx->window) return -1;
    rx->off_samples = (long)llround(cfg->skip_sec * cfg->fs);
    /* align the start offset to a code period so the window cadence is clean */
    rx->off_samples -= rx->off_samples % rx->code_sp;
    if (rx->off_samples < 0) rx->off_samples = 0;
    return 0;
}

void e1b_receiver_free(e1b_receiver_t *rx)
{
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
static bool sv_t_tx(const e1b_channel_t *c, double *t_tx, uint32_t *week)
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

        /* Run PVT solver at 1 Hz */
        if (k % (int)llround(1.0 / E1B_E1_CODE_PERIOD) == 0) {
            pvt_obs_t obs[MAX_SATS];
            int num_obs = 0;
            double tow_ref = 0.0;
            for (int i = 0; i < rx->n_chans; i++) {
                const e1b_channel_t *c = &rx->chans[i];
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
                    const e1b_channel_t *c = &rx->chans[i];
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
        memmove(rx->window, rx->window + n, (size_t)n * sizeof(e1b_cf_t));
        k++;
    }
}

void e1b_receiver_report_human(const e1b_receiver_t *rx, FILE *out)
{
    fprintf(out, "\n===== run stats (%.1f s processed) =====\n", rx->data_sec);
    fprintf(out, "%-4s %-6s %-8s %-9s %-6s %-5s %-4s\n",
            "SV", "state", "cn0", "dopp", "locks", "words", "eph");
    for (int i = 0; i < rx->n_chans; i++) {
        const e1b_channel_t *c = &rx->chans[i];
        const char *st = e1b_channel_is_tracking(c) ? "TRCK"
                       : e1b_channel_is_acquiring(c) ? "ACQ" : "IDLE";
        fprintf(out, "E%02d  %-6s %-8.1f %-9.0f %-6lu %-5lu %d/5%s\n",
                c->prn, st, c->trk.cn0, c->trk.doppler_hz, c->locks,
                c->nav.words_ok, e1b_ephemeris_pages(&c->nav.eph),
                e1b_ephemeris_is_valid(&c->nav.eph) ? " VALID" : "");
    }
}

void e1b_receiver_report_json(const e1b_receiver_t *rx, FILE *out)
{
    fprintf(out, "{\n  \"data_sec\": %.3f,\n  \"sats\": [\n", rx->data_sec);
    bool first = true;
    for (int i = 0; i < rx->n_chans; i++) {
        const e1b_channel_t *c = &rx->chans[i];
        const ephem_t *e = &c->nav.eph;
        if (!first) fprintf(out, ",\n");
        first = false;
        double t_tx = 0.0; uint32_t week = 0;
        bool anch = sv_t_tx(c, &t_tx, &week);
        fprintf(out, "    {\n");
        fprintf(out, "      \"prn\": %d, \"constellation\": \"GAL\",\n", c->prn);
        fprintf(out, "      \"tracking\": %s, \"cn0\": %.1f, \"doppler_hz\": %.1f,\n",
                e1b_channel_is_tracking(c) ? "true" : "false", c->trk.cn0, c->trk.doppler_hz);
        fprintf(out, "      \"locks\": %lu, \"words_ok\": %lu, \"eph_pages\": %d,\n",
                c->locks, c->nav.words_ok, e1b_ephemeris_pages(e));
        fprintf(out, "      \"measurement\": { \"trk_phase\": %.9f, \"code_off_sec\": %.12e, "
                     "\"carrier_cyc\": %.6f, \"doppler_hz\": %.3f, \"cn0\": %.2f, \"lock_id\": %lu }",
                c->meas.trk_phase, c->meas.code_off_sec, c->meas.carrier_cyc,
                c->meas.doppler_hz, c->meas.cn0, c->meas.lock_id);
        if (anch)
            fprintf(out, ",\n      \"t_tx\": { \"week\": %u, \"tow_sec\": %.9f }", week, t_tx);
        if (e1b_ephemeris_is_valid(e)) {
            fprintf(out, ",\n      \"ephemeris\": { \"valid\": true, \"week\": %u, \"tow\": %u, "
                         "\"toe\": %.1f, \"toc\": %.1f, \"iode\": %u, \"sisa\": %u, \"health\": %u,\n",
                    e->toe.week, e->tow, e->toe.sec, e->toc.sec, e->iode, e->urai, e->svhlth);
            fprintf(out, "        \"a\": %.6f, \"ecc\": %.12e, \"i0\": %.12e, \"omg0\": %.12e, "
                         "\"omg\": %.12e, \"omg_dot\": %.6e, \"m0\": %.12e, \"deln\": %.6e, \"i_dot\": %.6e,\n",
                    e->A, e->ecc, e->inc0, e->OMG0, e->aop, e->OMGd, e->M0, e->deltan, e->idot);
            fprintf(out, "        \"cuc\": %.6e, \"cus\": %.6e, \"crc\": %.4f, \"crs\": %.4f, "
                         "\"cic\": %.6e, \"cis\": %.6e,\n",
                    e->cuc, e->cus, e->crc, e->crs, e->cic, e->cis);
            fprintf(out, "        \"af0\": %.12e, \"af1\": %.12e, \"af2\": %.6e, \"bgd\": %.6e }",
                    e->af[0], e->af[1], e->af[2], e->tgd[0]);
        } else {
            fprintf(out, ",\n      \"ephemeris\": { \"valid\": false }");
        }
        fprintf(out, "\n    }");
    }
    fprintf(out, "\n  ]\n}\n");
}
