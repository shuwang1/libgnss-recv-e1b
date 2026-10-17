#include "receiver.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "pvt_solver.h"
#include "output.h"
#include "satellite_pvt.h"


void e1b_receiver_report_human(const e1b_receiver_t *rx, FILE *out)
{
    fprintf(out, "\n===== run stats (%.1f s processed) =====\n", rx->data_sec);
    fprintf(out, "%-4s %-6s %-8s %-9s %-6s %-5s %-4s\n",
            "SV", "state", "cn0", "dopp", "locks", "words", "eph");
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        const char *st = e1b_channel_is_tracking(c) ? "TRCK"
                       : e1b_channel_is_acquiring(c) ? "ACQ" : "IDLE";
        fprintf(out, "E%02d  %-6s %-8.1f %-9.0f %-6lu %-5lu %d/5%s\n",
                c->prn, st, c->trk.cn0, c->trk.doppler_hz, c->locks,
                c->nav.words_ok, e1b_ephemeris_pages(&c->nav.eph),
                e1b_ephemeris_is_valid(&c->nav.eph) ? " VALID" : "");
    }

    /* Nav decode health, cumulative over the run. Listed for every channel that
     * was fed, whether or not it decoded: conditioning this on words_ok == 0
     * would censor the good case the numbers must be read against. syms_fed is
     * the co-located emitter -- if it is 0 the decoder was never fed and every
     * other zero on the row proves nothing. Read the row as: pream==0 means the
     * 250-symbol window never aligned; pream>0 with crc==0 means page-parts did
     * not pair (orphan); crc>0 with crc_no==crc means bit errors past Viterbi. */
    fprintf(out, "\n----- nav decode health (cumulative over the run) -----\n");
    fprintf(out, "%-4s %-9s %-6s %-6s %-7s %-6s %-6s %-6s %-6s\n",
            "SV", "syms_fed", "pream", "even", "orphan", "crc", "crc_ok", "crc_no", "words");
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        if (c->nav.symbols_fed == 0) continue;
        fprintf(out, "E%02d  %-9lu %-6lu %-6lu %-7lu %-6lu %-6lu %-6lu %-6lu\n",
                c->prn, c->nav.symbols_fed, c->nav.preamble_hits, c->nav.parts_even,
                c->nav.parts_odd_orphan, c->nav.crc_attempts, c->nav.crc_ok,
                c->nav.crc_fail, c->nav.words_ok);
    }
}

void e1b_receiver_report_json(const e1b_receiver_t *rx, FILE *out)
{
    fprintf(out, "{\n  \"data_sec\": %.3f,\n  \"sats\": [\n", rx->data_sec);
    bool first = true;
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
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
        fprintf(out, "      \"nav_health\": { \"symbols_fed\": %lu, \"preamble_hits\": %lu, "
                     "\"parts_even\": %lu, \"parts_odd_orphan\": %lu, \"crc_attempts\": %lu, "
                     "\"crc_ok\": %lu, \"crc_fail\": %lu },\n",
                c->nav.symbols_fed, c->nav.preamble_hits, c->nav.parts_even,
                c->nav.parts_odd_orphan, c->nav.crc_attempts, c->nav.crc_ok,
                c->nav.crc_fail);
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
