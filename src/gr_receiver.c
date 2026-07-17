#include "gr_receiver.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

int gr_receiver_init(gr_receiver_t *rx, const gr_receiver_config_t *cfg)
{
    memset(rx, 0, sizeof(*rx));
    rx->cfg = *cfg;
    if (gr_recording_open(&rx->rec, cfg->path, cfg->fmt, cfg->fs) != 0)
        return -1;

    rx->code_sp = (int)llround(cfg->fs * GR_E1_CODE_PERIOD);
    rx->n_chans = cfg->n_prns;
    rx->chans = (gr_channel_t *)calloc((size_t)rx->n_chans, sizeof(gr_channel_t));
    if (!rx->chans) return -1;
    for (int i = 0; i < rx->n_chans; i++) {
        if (gr_channel_init(&rx->chans[i], cfg->prns[i], cfg->fs, cfg->fi,
                            cfg->invert_spectrum, cfg->verbose) != 0)
            return -1;
    }
    rx->window = (gr_cf_t *)malloc((size_t)2 * rx->code_sp * sizeof(gr_cf_t));
    if (!rx->window) return -1;
    rx->off_samples = (long)llround(cfg->skip_sec * cfg->fs);
    /* align the start offset to a code period so the window cadence is clean */
    rx->off_samples -= rx->off_samples % rx->code_sp;
    if (rx->off_samples < 0) rx->off_samples = 0;
    return 0;
}

void gr_receiver_free(gr_receiver_t *rx)
{
    if (rx->chans) {
        for (int i = 0; i < rx->n_chans; i++)
            gr_channel_free(&rx->chans[i]);
        free(rx->chans);
    }
    free(rx->window);
    gr_recording_close(&rx->rec);
}

static bool all_eph_complete(const gr_receiver_t *rx)
{
    for (int i = 0; i < rx->n_chans; i++)
        if (!gr_channel_ephemeris_complete(&rx->chans[i]))
            return false;
    return rx->n_chans > 0;
}

/* Admit idle channels wanting to search, up to the concurrency cap. */
static void admit_acquisitions(gr_receiver_t *rx)
{
    int acquiring = 0;
    for (int i = 0; i < rx->n_chans; i++)
        if (gr_channel_is_acquiring(&rx->chans[i])) acquiring++;
    for (int i = 0; i < rx->n_chans && acquiring < GR_MAX_CONCURRENT_ACQ; i++) {
        if (gr_channel_wants_acq(&rx->chans[i])) {
            gr_channel_admit_acquisition(&rx->chans[i]);
            acquiring++;
        }
    }
}

void gr_receiver_run(gr_receiver_t *rx)
{
    int n = rx->code_sp;
    /* Prime: read the first code period into the first half of the window. */
    if (gr_recording_read(&rx->rec, rx->off_samples, (size_t)n, rx->window) != 0)
        return;
    rx->off_samples += n;

    long k = 1;
    for (;;) {
        /* Read the current code period into the second half of the window. */
        if (gr_recording_read(&rx->rec, rx->off_samples, (size_t)n,
                              rx->window + n) != 0)
            break;
        rx->off_samples += n;
        double ts = (double)k * GR_E1_CODE_PERIOD;
        rx->data_sec = ts;

        admit_acquisitions(rx);
        for (int i = 0; i < rx->n_chans; i++)
            gr_channel_process(&rx->chans[i], rx->window, ts);

        if (rx->cfg.max_sec > 0.0 && ts >= rx->cfg.max_sec)
            break;
        if (rx->cfg.exit_on_eph && all_eph_complete(rx))
            break;

        /* Current period becomes the previous period for the next window. */
        memmove(rx->window, rx->window + n, (size_t)n * sizeof(gr_cf_t));
        k++;
    }
}

void gr_receiver_report_human(const gr_receiver_t *rx, FILE *out)
{
    fprintf(out, "\n===== run stats (%.1f s processed) =====\n", rx->data_sec);
    fprintf(out, "%-4s %-6s %-8s %-9s %-6s %-5s %-4s\n",
            "SV", "state", "cn0", "dopp", "locks", "words", "eph");
    for (int i = 0; i < rx->n_chans; i++) {
        const gr_channel_t *c = &rx->chans[i];
        const char *st = gr_channel_is_tracking(c) ? "TRCK"
                       : gr_channel_is_acquiring(c) ? "ACQ" : "IDLE";
        fprintf(out, "E%02d  %-6s %-8.1f %-9.0f %-6lu %-5lu %d/5%s\n",
                c->prn, st, c->cn0, c->doppler_hz, c->locks,
                c->nav.words_ok, gr_ephemeris_pages(&c->nav.eph),
                gr_ephemeris_is_valid(&c->nav.eph) ? " VALID" : "");
    }
}

/* GST transmit time (s of week) at the last snapshot, if anchored. */
static bool sv_t_tx(const gr_channel_t *c, double *t_tx, uint32_t *week)
{
    if (!c->nav.has_anchor) return false;
    *t_tx = c->nav.anchor_tow_sec + (c->meas.trk_phase - c->nav.anchor_trk_phase)
          - c->meas.code_off_sec;
    *week = c->nav.anchor_week;
    return true;
}

void gr_receiver_report_json(const gr_receiver_t *rx, FILE *out)
{
    fprintf(out, "{\n  \"data_sec\": %.3f,\n  \"sats\": [\n", rx->data_sec);
    bool first = true;
    for (int i = 0; i < rx->n_chans; i++) {
        const gr_channel_t *c = &rx->chans[i];
        const gr_ephemeris_t *e = &c->nav.eph;
        if (!first) fprintf(out, ",\n");
        first = false;
        double t_tx = 0.0; uint32_t week = 0;
        bool anch = sv_t_tx(c, &t_tx, &week);
        fprintf(out, "    {\n");
        fprintf(out, "      \"prn\": %d, \"constellation\": \"GAL\",\n", c->prn);
        fprintf(out, "      \"tracking\": %s, \"cn0\": %.1f, \"doppler_hz\": %.1f,\n",
                gr_channel_is_tracking(c) ? "true" : "false", c->cn0, c->doppler_hz);
        fprintf(out, "      \"locks\": %lu, \"words_ok\": %lu, \"eph_pages\": %d,\n",
                c->locks, c->nav.words_ok, gr_ephemeris_pages(e));
        fprintf(out, "      \"measurement\": { \"trk_phase\": %.9f, \"code_off_sec\": %.12e, "
                     "\"carrier_cyc\": %.6f, \"doppler_hz\": %.3f, \"cn0\": %.2f, \"lock_id\": %lu }",
                c->meas.trk_phase, c->meas.code_off_sec, c->meas.carrier_cyc,
                c->meas.doppler_hz, c->meas.cn0, c->meas.lock_id);
        if (anch)
            fprintf(out, ",\n      \"t_tx\": { \"week\": %u, \"tow_sec\": %.9f }", week, t_tx);
        if (gr_ephemeris_is_valid(e)) {
            fprintf(out, ",\n      \"ephemeris\": { \"valid\": true, \"week\": %u, \"tow\": %u, "
                         "\"toe\": %u, \"toc\": %u, \"iode\": %u, \"sisa\": %u, \"health\": %u,\n",
                    e->week, e->tow, e->toe, e->toc, e->iode, e->sva, e->svh);
            fprintf(out, "        \"a\": %.6f, \"ecc\": %.12e, \"i0\": %.12e, \"omg0\": %.12e, "
                         "\"omg\": %.12e, \"omg_dot\": %.6e, \"m0\": %.12e, \"deln\": %.6e, \"i_dot\": %.6e,\n",
                    e->a, e->ecc, e->i0, e->omg0, e->omg, e->omg_dot, e->m0, e->deln, e->i_dot);
            fprintf(out, "        \"cuc\": %.6e, \"cus\": %.6e, \"crc\": %.4f, \"crs\": %.4f, "
                         "\"cic\": %.6e, \"cis\": %.6e,\n",
                    e->cuc, e->cus, e->crc, e->crs, e->cic, e->cis);
            fprintf(out, "        \"af0\": %.12e, \"af1\": %.12e, \"af2\": %.6e, \"bgd\": %.6e }",
                    e->f0, e->f1, e->f2, e->tgd);
        } else {
            fprintf(out, ",\n      \"ephemeris\": { \"valid\": false }");
        }
        fprintf(out, "\n    }");
    }
    fprintf(out, "\n  ]\n}\n");
}
