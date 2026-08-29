/**
 * @file test_l1_gen_to_recv_e2e.c
 * @brief End-to-End Integration Test: libgnss-gen-l1 (E1-B generator) -> libgnss-recv-e1b (Receiver)
 *
 * Steps:
 * 1. Initialize and run libgnss-gen-l1 for 35.0 seconds (350 steps of 100 ms) using
 *    multi-constellation RINEX-3 broadcast ephemeris in Galileo E1-B mode to synthesize
 *    a multi-satellite SC16 binary recording.
 * 2. Feed the generated SC16 IQ recording into the libgnss-recv-e1b multi-channel receiver.
 * 3. Verify acquisition, carrier/code tracking lock, and multi-satellite receiver metrics.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <assert.h>
#include <unistd.h>

/* Receiver Headers */
#include "receiver.h"
#include "ephemeris.h"
#include "constants.h"
#include "logger.h"

/* Generator (libgnss-gen-l1) Headers */
#include "simulator_api.h"
#include "date_time.h"
#include "coordinates.h"

#define SIM_FS 2484000.0 // 2.484 MHz
#define SIM_DURATION_S 35
#define SIM_OUTPUT_FILE "l1_gal_sim_e2e.bin"

static int run_generator(const char *rnx_path, const char *out_path) {
    printf("\n--- Step 1: Running libgnss-gen-l1 Galileo E1-B Simulation (%d s) ---\n", SIM_DURATION_S);

    Simulation_Config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    strncpy(cfg.nav_file, rnx_path, MAX_CHAR - 1);
    cfg.samp_freq = SIM_FS;
    cfg.data_format = SC16;
    cfg.iduration = SIM_DURATION_S * 10; // 100 ms steps
    cfg.elvMask = 5.0;
    cfg.gal_enabled = TRUE;
    cfg.gps_enabled = FALSE;
    cfg.bds_enabled = FALSE;
    cfg.glo_enabled = FALSE;
    cfg.num_receivers = 1;
    cfg.receivers[0].staticMode = TRUE;
    cfg.gt0.week = -1; // Auto-detect reference epoch from RINEX

    // Tokyo Station Coordinates: 35.6674 N, 139.7917 E, 100 m
    double d2r = M_PI / 180.0;
    double llh[3] = {35.6674 * d2r, 139.7917 * d2r, 100.0};
    llh2xyz(llh, cfg.receivers[0].xyz0);
    strncpy(cfg.receivers[0].out_file, out_path, MAX_CHAR - 1);

    Simulation_Context_t *ctx = simulator_init(&cfg);
    if (!ctx) {
        fprintf(stderr, "FAIL: simulator_init returned NULL\n");
        return -1;
    }

    printf("  Simulation initialized: ephemeris loaded (neph=%d).\n", ctx->neph);

    int total_steps = SIM_DURATION_S * 10;
    for (int step = 0; step < total_steps; step++) {
        simulator_step(ctx, step);
    }

    simulator_cleanup(ctx);

    FILE *fp = fopen(out_path, "rb");
    if (!fp) {
        fprintf(stderr, "FAIL: Output binary %s not created\n", out_path);
        return -1;
    }
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fclose(fp);

    long expected_bytes = (long)(total_steps * (int)(SIM_FS * 0.1) * 2 * sizeof(int16_t));
    printf("  Generated %ld bytes (%d steps of 100 ms at %.0f Hz).\n", fsz, total_steps, SIM_FS);
    assert(fsz == expected_bytes);

    return 0;
}

static int run_receiver(const char *bin_path) {
    printf("\n--- Step 2: Running libgnss-recv-e1b Multi-Channel Receiver ---\n");

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = bin_path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = SIM_FS;
    cfg.fi = 0.0;
    cfg.invert_spectrum = false;
    cfg.skip_sec = 0.0;
    cfg.max_sec = 0.0; // Process entire recording
    cfg.exit_on_eph = false;
    cfg.verbose = false;

    // Search PRNs 1..36
    cfg.n_prns = 36;
    for (int i = 0; i < 36; i++) {
        cfg.prns[i] = i + 1;
    }

    e1b_receiver_t rx;
    if (e1b_receiver_init(&rx, &cfg) != 0) {
        fprintf(stderr, "FAIL: e1b_receiver_init failed\n");
        return -1;
    }

    printf("  Receiver initialized with %d channels. Processing baseband stream...\n", rx.n_chans);
    e1b_receiver_run(&rx);

    printf("\n--- Step 3: Receiver Results & Channel Lock Metrics ---\n");
    int tracked_sats = 0;
    int valid_eph_sats = 0;
    int words_decoded = 0;

    for (int i = 0; i < rx.n_chans; i++) {
        const E1B_Channel_t *ch = &rx.chans[i];
        const ephem_t *e = &ch->nav.eph;
        int valid = e1b_ephemeris_is_valid(e);
        int pages = e1b_ephemeris_pages(e);

        if (ch->state == E1B_ST_TRACK || ch->trk_streak > 0) tracked_sats++;
        if (valid) valid_eph_sats++;
        words_decoded += ch->nav.words_ok;

        if (ch->state == E1B_ST_TRACK || ch->trk_streak > 0 || ch->nav.words_ok > 0) {
            printf("  GAL E%02d: State=%-5s  C/N0=%5.1f dB-Hz  Dopp=%7.1f Hz  n_seen=%-5lu  Words_OK=%-3lu  Eph_Pages=%d/5  Valid=%d  Anchored=%d\n",
                   ch->prn,
                   (ch->state == E1B_ST_TRACK) ? "TRACK" : (ch->state == E1B_ST_ACQ) ? "ACQ" : "IDLE",
                   ch->trk.cn0,
                   ch->trk.doppler_hz,
                   (unsigned long)ch->nav.n_seen,
                   ch->nav.words_ok,
                   pages,
                   valid,
                   ch->nav.has_anchor);
        }
    }

    printf("\n  Summary: %d tracked satellites, %d decoded I/NAV words, %d complete ephemerides recovered.\n",
           tracked_sats, words_decoded, valid_eph_sats);

    assert(tracked_sats >= 1);

    e1b_receiver_free(&rx);
    return 0;
}

int main(void) {
    printf("=================================================================\n");
    printf("  libgnss-gen-l1 -> libgnss-recv-e1b Full E2E Integration Test   \n");
    printf("=================================================================\n");

    const char *rnx_path = "data/rinex_files/20feb2022.rnx";
    if (access(rnx_path, R_OK) != 0) {
        rnx_path = "../libgnss-gen-e1b/data/rinex_files/20feb2022.rnx";
    }

    int rc = run_generator(rnx_path, SIM_OUTPUT_FILE);
    if (rc != 0) {
        fprintf(stderr, "Generator phase failed\n");
        return 1;
    }

    rc = run_receiver(SIM_OUTPUT_FILE);
    if (rc != 0) {
        fprintf(stderr, "Receiver phase failed\n");
        unlink(SIM_OUTPUT_FILE);
        return 1;
    }

    unlink(SIM_OUTPUT_FILE);
    char meta_path[128];
    snprintf(meta_path, sizeof(meta_path), "%s.sigmf-meta", SIM_OUTPUT_FILE);
    unlink(meta_path);

    printf("\n=================================================================\n");
    printf("  [SUCCESS] End-to-End Integration Test PASSED 100%%\n");
    printf("=================================================================\n");
    return 0;
}
