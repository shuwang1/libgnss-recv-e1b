#include "receiver.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "pvt_solver.h"
#include "output.h"
#include "satellite_pvt.h"
#include "gnss_recv_json.h"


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
    fprintf(out, "%-4s %-9s %-6s %-6s %-7s %-6s %-6s %-6s %-6s %-5s %-6s %-6s %-5s\n",
            "SV", "syms_fed", "pream", "even", "orphan", "crc", "crc_ok", "crc_no", "words",
            "d250", "dmin", "dmax", "trnc");
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        if (c->nav.symbols_fed == 0) continue;
        /* Spacing between consecutive preamble hits. Real page-parts are exactly
         * E1B_INAV_PAGE_PART_SYMBOLS apart, while a 10-symbol match has a
         * ~4 x 2^-10 false-alarm rate per tested window position, so d250 near
         * pream-1 means real framing and d250 near 0 means the hits are noise.
         * trnc=yes marks a run whose hits overflowed the array, making d250 a
         * lower bound rather than a total. */
        unsigned long d250 = 0, dmin = 0, dmax = 0;
        for (unsigned k = 1; k < c->nav.n_hits; k++) {
            unsigned long d = (unsigned long)c->nav.hit_idx[k]
                            - (unsigned long)c->nav.hit_idx[k - 1];
            if (d == E1B_INAV_PAGE_PART_SYMBOLS) d250++;
            if (k == 1 || d < dmin) dmin = d;
            if (k == 1 || d > dmax) dmax = d;
        }
        fprintf(out, "E%02d  %-9lu %-6lu %-6lu %-7lu %-6lu %-6lu %-6lu %-6lu %-5lu %-6lu %-6lu %-5s\n",
                c->prn, c->nav.symbols_fed, c->nav.preamble_hits, c->nav.parts_even,
                c->nav.parts_odd_orphan, c->nav.crc_attempts, c->nav.crc_ok,
                c->nav.crc_fail, c->nav.words_ok, d250, dmin, dmax,
                c->nav.hits_truncated ? "yes" : "no");
    }
}

void e1b_receiver_report_json(const e1b_receiver_t *rx, FILE *out)
{
    fprintf(out, "{\n");
    if (rx->truth_evaluated) {
        fprintf(out, "  \"truth_3d_error_m\": %.4f,\n  \"truth_gate_pass\": %s,\n",
                rx->truth_3d_error, rx->truth_pass ? "true" : "false");
    }
    fprintf(out, "  \"s3_receipt_complete\": %s,\n",
            rx->s3_receipt_complete ? "true" : "false");
    fprintf(out, "  \"data_sec\": %.3f,\n  \"sats\": [\n", rx->data_sec);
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
                     "\"crc_ok\": %lu, \"crc_fail\": %lu, \"crc_fail_after_ok\": %lu },\n",
                c->nav.symbols_fed, c->nav.preamble_hits, c->nav.parts_even,
                c->nav.parts_odd_orphan, c->nav.crc_attempts, c->nav.crc_ok,
                c->nav.crc_fail, c->nav.crc_fail_after_ok);
        fprintf(out, "      \"osnma\": { \"active\": %s, \"pages\": %u, \"pages_nonzero\": %u, "
                     "\"subframes\": %u, \"nma_status\": \"%s\", \"cid\": %u, \"cpks\": %u, "
                     "\"dsm_id\": %u, \"bid\": %u, \"authenticated\": %s },\n",
                c->nav.osnma.osnma_active ? "true" : "false",
                c->nav.osnma.pages_received,
                c->nav.osnma.pages_nonzero,
                c->nav.osnma.subframes_complete,
                c->nav.osnma.last_hkroot.valid
                    ? galileo_osnma_status_name(c->nav.osnma.last_hkroot.nma_status)
                    : "PENDING",
                (unsigned)c->nav.osnma.last_hkroot.cid,
                (unsigned)c->nav.osnma.last_hkroot.cpks,
                (unsigned)c->nav.osnma.last_hkroot.dsm_id,
                (unsigned)c->nav.osnma.last_hkroot.bid,
                c->nav.osnma.authenticated ? "true" : "false");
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
            fprintf(out, "        \"af0\": %.12e, \"af1\": %.12e, \"af2\": %.6e, \"bgd\": %.6e, \"bgd_e5a\": %.6e, \"bgd_e5b\": %.6e,\n",
                    e->af[0], e->af[1], e->af[2], e->tgd[1], e->tgd[0], e->tgd[1]);
            fprintf(out, "        \"gal_iono_valid\": %s, \"ai0\": %.12e, \"ai1\": %.12e, \"ai2\": %.12e, \"iono_storm\": %u }",
                    e->gal_iono_valid ? "true" : "false",
                    e->ai0, e->ai1, e->ai2, (unsigned)e->iono_storm);
        } else {
            fprintf(out, ",\n      \"ephemeris\": { \"valid\": false }");
        }
        fprintf(out, "\n    }");
    }
    fprintf(out, "\n  ],\n  \"navigation\": {\n");
    unsigned long total_crc_ok = 0;
    int eph_rf_cnt = 0;
    for (int i = 0; i < rx->n_chans; i++) {
        total_crc_ok += rx->chans[i].nav.crc_ok;
        if (rx->chans[i].nav.eph_from_rf && e1b_ephemeris_is_valid(&rx->chans[i].nav.eph)) {
            eph_rf_cnt++;
        }
    }
    fprintf(out, "    \"subframes_accepted\": %lu,\n", total_crc_ok);
    fprintf(out, "    \"ephemerides_decoded\": %d,\n", eph_rf_cnt);
    fprintf(out, "    \"channels\": [");
    bool first_nav = true;
    for (int i = 0; i < rx->n_chans; i++) {
        const E1B_Channel_t *c = &rx->chans[i];
        if (c->locks == 0) continue;
        double cn0_val = (c->mean_cn0 > 0.0) ? c->mean_cn0 : c->trk.cn0;
        bool rf_eph = c->nav.eph_from_rf && e1b_ephemeris_is_valid(&c->nav.eph) && (c->nav.crc_ok > 0);
        int32_t iod = rf_eph ? ((c->nav.committed_iodnav >= 0) ? c->nav.committed_iodnav : (int32_t)c->nav.eph.iode) : -1;
        fprintf(out, "%s\n      {\"prn\": %d, \"mean_cn0_dbhz\": %.2f, \"mean_doppler_hz\": %.2f, "
                     "\"bit_synced\": %s, \"nav_synced\": %s, \"eph_valid\": %s, \"iod\": %d, \"crc_ok\": %lu}",
                first_nav ? "" : ",",
                c->prn, cn0_val, c->trk.doppler_hz,
                (c->nav.crc_ok > 0) ? "true" : "false",
                (c->nav.crc_ok > 0) ? "true" : "false",
                rf_eph ? "true" : "false",
                (int)iod, c->nav.crc_ok);
        first_nav = false;
    }
    fprintf(out, "\n    ]\n  },\n  \"fixes\": [");
    for (int i = 0; i < rx->n_fixes; i++) {
        const e1b_json_fix_t *f = &rx->fixes[i];
        fprintf(out, "%s\n    { \"tow_s\": %.3f, \"lat_deg\": %.8f, \"lon_deg\": %.8f, \"alt_m\": %.3f, "
                     "\"ecef\": [%.3f, %.3f, %.3f], \"pdop\": %.2f }",
                (i > 0) ? "," : "", f->tow_s, f->lat_deg, gnss_normalize_lon_deg(f->lon_deg), f->alt_m,
                f->ecef[0], f->ecef[1], f->ecef[2], f->pdop);
    }
    fprintf(out, "\n  ]\n}\n");
}
