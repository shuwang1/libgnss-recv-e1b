/*
 * test_sdr_sim_recv — integration test: galileo-sdr-sim → receiver.
 *
 * Reads an ishort IQ file produced by the galileo-sdr-sim signal generator
 * and runs the receiver's full acquisition → tracking → I/NAV decode chain.
 * Verifies that at least one satellite's ephemeris is successfully decoded.
 *
 * Usage: test_sdr_sim_recv <ishort_file> [prn1,prn2,...]
 *   If no PRNs given, searches PRN 1-36.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "receiver.h"
#include "ephemeris.h"

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <ishort_file> [prn1,prn2,...]\n", argv[0]);
        return 1;
    }

    const char *path = argv[1];

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt  = E1B_IQ_2XI16;
    cfg.fs   = 2484000.0;
    cfg.fi   = 0.0;
    cfg.invert_spectrum = false;
    cfg.skip_sec = 0.0;
    cfg.max_sec  = 0.0;          /* process entire file */
    cfg.exit_on_eph = true;      /* stop once all requested PRNs have eph */
    cfg.verbose  = true;

    /* Parse PRN list or default to 1-36 */
    if (argc >= 3) {
        cfg.n_prns = 0;
        char *tok = strtok(argv[2], ",");
        while (tok && cfg.n_prns < 64) {
            cfg.prns[cfg.n_prns++] = atoi(tok);
            tok = strtok(NULL, ",");
        }
    } else {
        cfg.n_prns = 36;
        for (int i = 0; i < 36; i++)
            cfg.prns[i] = i + 1;
    }

    printf("== galileo-sdr-sim → receiver integration test ==\n");
    printf("  file: %s\n", path);
    printf("  fs:   %.0f Hz   fi: %.0f Hz   fmt: 2xi16\n", cfg.fs, cfg.fi);
    printf("  PRNs:");
    for (int i = 0; i < cfg.n_prns; i++) printf(" %d", cfg.prns[i]);
    printf("\n\n");

    e1b_receiver_t rx;
    if (e1b_receiver_init(&rx, &cfg) != 0) {
        printf("FAIL: could not open recording\n");
        return 1;
    }

    e1b_receiver_run(&rx);

    /* Count decoded ephemerides */
    int n_valid = 0;
    int n_tracked = 0;
    printf("\n== Results ==\n");
    for (int i = 0; i < rx.n_chans; i++) {
        const e1b_channel_t *ch = &rx.chans[i];
        const e1b_ephemeris_t *e = &ch->nav.eph;
        int valid = e1b_ephemeris_is_valid(e);
        int pages = e1b_ephemeris_pages(e);
        if (ch->state == E1B_ST_TRACK || ch->trk_streak > 0) n_tracked++;
        if (valid) n_valid++;
        printf("  E%02d: cn0=%5.1f  words_ok=%-4lu eph=%d/5  valid=%d  anchored=%d\n",
               ch->prn, ch->trk.cn0, ch->nav.words_ok, pages, valid, ch->nav.has_anchor);
    }

    printf("\n  tracked: %d   ephemerides decoded: %d / %d PRNs\n",
           n_tracked, n_valid, rx.n_chans);

    int ok = (n_valid > 0);
    printf("== %s ==\n", ok ? "PASS" : "FAIL");

    e1b_receiver_free(&rx);
    return ok ? 0 : 1;
}
