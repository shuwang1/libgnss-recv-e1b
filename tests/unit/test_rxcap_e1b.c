/*
 * test_rxcap_e1b.c — Milestone 1 & Phase 2 deterministic verification suite
 * for Galileo E1B native zero-cache gnss_rxcap_v1 live engine.
 */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "unity.h"
#include "e1b_live_engine.h"
#include "channel.h"
#include "inav.h"
#include "ephemeris.h"
#include "signal.h"
#include "constants.h"
#include "satellite_pvt.h"
#include "pvt_solver.h"
#include "coordinates.h"
#include "acquisition_compute_1d.h"
#include "acquisition_config.h"
#include "peak_search.h"

#include <complex.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void setUp(void) {}
void tearDown(void) {}

static void make_test_ephem(ephem_t *e, int prn, uint32_t iod, uint32_t week, uint32_t tow)
{
    e1b_ephemeris_init(e, prn);
    e->ts_sec = 1.0;
    e->iode = iod;
    e->toe.week = (int32_t)week;
    e->toc.week = (int32_t)week;
    e->toe.sec = 3600.0;
    e->toc.sec = 3600.0;
    e->tow = tow;
    e->sqrtA = 5440.6;
    e->A = e->sqrtA * e->sqrtA;
    e->ecc = 0.0003;
    e->inc0 = 0.977;
    e->OMG0 = 1.2;
    e->aop = 0.5;
    e->M0 = 0.8;
    e->OMGd = -5.4e-9;
    e->deltan = 3.0e-9;
    e->idot = 1.0e-10;
    e->af[0] = 0.0; /* Deliberately zero: valid zero-valued clock bias check */
    e->af[1] = 1.0e-12;
    e->af[2] = 0.0;
    e->tgd[0] = -1.0e-8f; /* BGD(E1,E5a) = -10 ns */
    e->tgd[1] = +2.5e-8f; /* BGD(E1,E5b) = +25 ns (unequal!) */
    e->svhlth = 0;
}

static void feed_encoded_word(e1b_inav_t *nav, const e1b_inav_word_t *w, double *ts, double *trk)
{
    uint8_t syms[500];
    e1b_inav_encode_page(w, syms);
    for (int i = 0; i < 500; i++) {
        double prompt = syms[i] ? +10.0 : -10.0;
        *ts += 0.004;
        *trk += 0.004;
        e1b_inav_feed(nav, prompt, *ts, *trk);
    }
}

void test_e1b_live_defaults(void)
{
    e1b_live_opts_t opts;
    e1b_live_opts_default(&opts, GNSS_RXCAP_V1_BACKEND_RTLSDR);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1575.42e6, opts.center_hz);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 2.56e6, opts.sampling_freq);
    TEST_ASSERT_DOUBLE_WITHIN(0.05, 49.6, opts.rtlsdr_gain_db);
    TEST_ASSERT_TRUE(opts.bias_tee_enable);
    TEST_ASSERT_FALSE(opts.enable_alt);
    TEST_ASSERT_TRUE(opts.enable_tropo);
    TEST_ASSERT_TRUE(opts.enable_iono);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 12000.0, opts.acq_doppler_max_hz);
    TEST_ASSERT_DOUBLE_WITHIN(0.1, 125.0, opts.acq_doppler_step_hz);
    TEST_ASSERT_EQUAL_INT(6, opts.acq_periods);
}

void test_sv_t_tx_gst_week_rollover(void)
{
    /* Astra verified probe case: week 1422, TOW 604799.996 s + 12 ms => week 1423, TOW 0.008 s */
    E1B_Channel_t ch;
    memset(&ch, 0, sizeof(ch));
    ch.nav.has_anchor = true;
    ch.nav.anchor_week = 1422u;
    ch.nav.anchor_tow_sec = 604799.996;
    ch.nav.anchor_trk_phase = 0.0;
    ch.meas.trk_phase = 0.012;
    ch.meas.code_off_sec = 0.0;

    double t_tx = 0.0;
    uint32_t wk = 0;
    TEST_ASSERT_TRUE(sv_t_tx(&ch, &t_tx, &wk));
    TEST_ASSERT_EQUAL_UINT32(1423u, wk);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.008, t_tx);

    /* Negative boundary wrap: week 1423, TOW 0.001 s - 0.003 s => week 1422, TOW 604799.998 s */
    ch.nav.anchor_week = 1423u;
    ch.nav.anchor_tow_sec = 0.001;
    ch.meas.trk_phase = 0.0;
    ch.meas.code_off_sec = 0.003;
    TEST_ASSERT_TRUE(sv_t_tx(&ch, &t_tx, &wk));
    TEST_ASSERT_EQUAL_UINT32(1422u, wk);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 604799.998, t_tx);
}

void test_inav_iodnav_word5_health_and_bgd_e5b(void)
{
    E1B_Channel_t ch;
    TEST_ASSERT_EQUAL_INT(0, e1b_channel_init_tracking_only(&ch, 7, 2.56e6, 0.0, false, false, 0));
    TEST_ASSERT_NULL(ch.acq.cpt); /* Zero 18.75 MiB per-channel acq grid! */

    ephem_t src;
    make_test_ephem(&src, 7, 42u, 1422u, 604798u); /* 2 s before week rollover! */

    double ts = 0.0, trk = 0.0;
    for (uint8_t wt = 1; wt <= 5; wt++) {
        e1b_inav_word_t w;
        e1b_inav_encode_word(&src, wt, &w);
        if (wt == 5) {
            /* Set unequal BGD(E1,E5a) vs BGD(E1,E5b) explicitly in word 5 bits:
             * bits 48..57 (0-based 47..56) = tgd[0], bits 58..67 (57..66) = tgd[1] */
            int32_t bgd_a = (int32_t)llround(-1.0e-8 / (1.0 / 4294967296.0));
            int32_t bgd_b = (int32_t)llround(+2.5e-8 / (1.0 / 4294967296.0));
            for (int b = 0; b < 10; b++) {
                w.bits[47 + b] = (uint8_t)(((uint32_t)bgd_a >> (9 - b)) & 1u);
                w.bits[57 + b] = (uint8_t)(((uint32_t)bgd_b >> (9 - b)) & 1u);
            }
            w.bits[69] = 0; w.bits[70] = 0; /* E1B HS = 0 (healthy) */
            w.bits[72] = 0;                 /* E1B DVS = 0 (valid)  */
        }
        feed_encoded_word(&ch.nav, &w, &ts, &trk);
    }

    TEST_ASSERT_TRUE(e1b_ephemeris_is_valid(&ch.nav.eph));
    TEST_ASSERT_TRUE(e1b_channel_is_healthy_for_pvt(&ch));
    TEST_ASSERT_EQUAL_UINT32(42u, ch.nav.eph.iode);
    TEST_ASSERT_TRUE(ch.nav.eph_from_rf);
    TEST_ASSERT_EQUAL_INT32(42, ch.nav.committed_iodnav);
    TEST_ASSERT_TRUE(isfinite(ch.nav.eph_arrival_s));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, ts, ch.nav.eph_arrival_s);
    /* Word 5 at tow=604798 + 2.0 s latency rolls anchor to week 1423, tow 0.0! */
    TEST_ASSERT_TRUE(ch.nav.has_anchor);
    TEST_ASSERT_EQUAL_UINT32(1423u, ch.nav.anchor_week);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 0.0, ch.nav.anchor_tow_sec);

    /* Verify single-frequency E1-B uses BGD(E1,E5b) = tgd[1], NOT tgd[0]! */
    ephem_t e_a = ch.nav.eph;
    ephem_t e_b = ch.nav.eph;
    e_a.tgd[0] = -5.0e-8f; e_a.tgd[1] = 0.0f;
    e_b.tgd[0] = +5.0e-8f; e_b.tgd[1] = +2.5e-8f;
    gal_satpos_t sp_a, sp_b;
    TEST_ASSERT_EQUAL_INT(0, predict_galileo_satellite_position(3600.0, 7, &e_a, &sp_a));
    TEST_ASSERT_EQUAL_INT(0, predict_galileo_satellite_position(3600.0, 7, &e_b, &sp_b));
    TEST_ASSERT_DOUBLE_WITHIN(1e-11, -2.5e-8, sp_b.clock_corr - sp_a.clock_corr);

    /* Overlapping new IODnav Word 1 must NOT corrupt committed IODnav=42 ephemeris */
    ephem_t src2 = src;
    src2.iode = 43u;
    src2.sqrtA = 5441.5;
    e1b_inav_word_t w1_new;
    e1b_inav_encode_word(&src2, 1, &w1_new);
    feed_encoded_word(&ch.nav, &w1_new, &ts, &trk);
    TEST_ASSERT_EQUAL_UINT32(42u, ch.nav.eph.iode);

    /* Word 5 with E1B DVS = 1 (bit 73 => bits[72] = 1) must reject SV from autonomous PVT */
    e1b_inav_word_t w5_dvs;
    e1b_inav_encode_word(&src, 5, &w5_dvs);
    w5_dvs.bits[72] = 1;
    feed_encoded_word(&ch.nav, &w5_dvs, &ts, &trk);
    TEST_ASSERT_FALSE(e1b_channel_is_healthy_for_pvt(&ch));

    e1b_channel_free(&ch);
}

void test_batch_acq_2n_shared_fft_parity_and_symbol_flip(void)
{
    const double fs = 2.56e6;
    const int N = 10240;
    const int K = 4;
    const size_t total = (size_t)(K + 1) * (size_t)N; /* 5 periods = 20 ms */
    Complex_float_t *sig_buf = (Complex_float_t *)calloc(total, sizeof(Complex_float_t));
    TEST_ASSERT_NOT_NULL(sig_buf);

    e1b_signal_e1b_t e01;
    TEST_ASSERT_EQUAL_INT(0, e1b_signal_e1b_init(&e01, 1));

    const double dopp_true = +11500.0; /* > +10 kHz R828D + MEO Doppler test! */
    const int delay_true = 3333;       /* mid-period delay testing bit-flip resilience */
    const int sym_signs[6] = { +1, -1, +1, -1, +1, -1 }; /* alternating I/NAV symbols! */

    for (size_t n = 0; n < total; n++) {
        int rel = (int)n - delay_true;
        int period_idx = (rel >= 0) ? (rel / N) : -1;
        int sample_in_p = ((rel % N) + N) % N;
        int chip_idx = (int)((long)sample_in_p * E1B_E1_CODE_LEN / N);
        float dsign = (period_idx >= 0 && period_idx < 6) ? (float)sym_signs[period_idx] : 1.0f;
        float code = dsign * (float)e01.code[chip_idx];
        double ph = 2.0 * M_PI * dopp_true * ((double)n / fs);
        sig_buf[n] = (float)(code * cos(ph)) + (float)(code * sin(ph)) * I;
    }

    int prns[2] = { 1, 2 };
    e1b_live_acq_hit_t hits[2];
    TEST_ASSERT_EQUAL_INT(0, e1b_live_batch_acq_search(
        sig_buf, total, fs, prns, 2, K,
        0.0, 12000.0, 125.0, 35.0, 2.0, 2, hits));

    TEST_ASSERT_TRUE(hits[0].acquired);
    TEST_ASSERT_DOUBLE_WITHIN(15.0, dopp_true, hits[0].doppler_hz);
    TEST_ASSERT_DOUBLE_WITHIN(1.5, (double)delay_true, hits[0].code_offset_samples);
    TEST_ASSERT_GREATER_THAN_DOUBLE(45.0, hits[0].cn0_dbhz);
    TEST_ASSERT_GREATER_THAN_DOUBLE(4.0, hits[0].pspr);
    TEST_ASSERT_FALSE(hits[1].acquired); /* PRN 2 not present */

    free(sig_buf);
}

/* Feeder thread for Milestone 1: streams quantized cu8 at 2.560 MS/s & +11.5 kHz
 * carrying CRC-valid I/NAV Word 5 pages through gnss_rxcap_v1 BACKEND_FAKE. */
typedef struct {
    gnss_rxcap_v1_t *rxcap;
    int prn;
    double dopp_hz;
    double duration_s;
    bool inject_faults;
} fake_feeder_args_t;

static void *fake_inav_feeder_thread(void *arg)
{
    fake_feeder_args_t *fa = (fake_feeder_args_t *)arg;
    const double fs = 2.56e6;
    const int N = 10240; /* 4 ms */
    e1b_signal_e1b_t sv;
    e1b_signal_e1b_init(&sv, fa->prn);

    ephem_t eph;
    make_test_ephem(&eph, fa->prn, 77u, 1422u, 123456u);
    e1b_inav_word_t w5;
    e1b_inav_encode_word(&eph, 5, &w5);
    uint8_t page500[500];
    e1b_inav_encode_page(&w5, page500);

    const uint64_t total_samples = (uint64_t)llround(fa->duration_s * fs);
    const size_t chunk_pairs = 4096; /* non-period-aligned chunking (odd callback schedule) */
    uint8_t *cu8 = (uint8_t *)malloc(chunk_pairs * 2u);
    if (!cu8) return NULL;

    double code_phase = 1234.0; /* sub-chips */
    double carr_phase = 0.0;
    const double code_rate = (double)E1B_E1_CODE_LEN / E1B_E1_CODE_PERIOD * (1.0 + fa->dopp_hz / E1B_L1_HZ);
    uint64_t sym_idx = 0;

    uint64_t sent = 0;
    bool gap_done = false;
    bool break_done = false;

    while (sent < total_samples) {
        if (fa->inject_faults && !gap_done && sent >= (uint64_t)(0.16 * fs)) {
            gnss_rxcap_v1_fake_inject_exact_gap(fa->rxcap, (uint64_t)N);
            gap_done = true;
        }
        if (fa->inject_faults && !break_done && sent >= (uint64_t)(0.32 * fs)) {
            gnss_rxcap_v1_fake_inject_unknown_break(fa->rxcap);
            break_done = true;
        }

        size_t take = (total_samples - sent < chunk_pairs) ? (size_t)(total_samples - sent) : chunk_pairs;
        for (size_t i = 0; i < take; i++) {
            int chip = (int)floor(code_phase);
            if (chip >= E1B_E1_CODE_LEN) chip -= E1B_E1_CODE_LEN;
            float dbit = page500[sym_idx % 500u] ? +1.0f : -1.0f;
            float amp = 24.0f * dbit * (float)sv.code[chip];
            float re = amp * (float)cos(carr_phase);
            float im = amp * (float)sin(carr_phase);
            int ui = (int)lrintf(re + 127.5f);
            int uq = (int)lrintf(im + 127.5f);
            if (ui < 0) ui = 0;
            if (ui > 255) ui = 255;
            if (uq < 0) uq = 0;
            if (uq > 255) uq = 255;
            cu8[2u * i] = (uint8_t)ui;
            cu8[2u * i + 1u] = (uint8_t)uq;

            code_phase += code_rate / fs;
            if (code_phase >= (double)E1B_E1_CODE_LEN) {
                code_phase -= (double)E1B_E1_CODE_LEN;
                sym_idx++;
            }
            carr_phase += 2.0 * M_PI * fa->dopp_hz / fs;
            if (carr_phase > 2.0 * M_PI) carr_phase -= 2.0 * M_PI;
            if (carr_phase < -2.0 * M_PI) carr_phase += 2.0 * M_PI;
        }

        struct timespec ts_now;
        clock_gettime(CLOCK_MONOTONIC, &ts_now);
        uint64_t mono_ns = (uint64_t)ts_now.tv_sec * 1000000000ULL + (uint64_t)ts_now.tv_nsec;

        /* Deliberately push an odd byte split on the first chunk to verify byte alignment */
        if (sent == 0 && take > 10) {
            gnss_rxcap_v1_fake_push_bytes(fa->rxcap, cu8, 17, mono_ns);
            gnss_rxcap_v1_fake_push_bytes(fa->rxcap, cu8 + 17, take * 2u - 17, mono_ns);
        } else {
            gnss_rxcap_v1_fake_push_bytes(fa->rxcap, cu8, take * 2u, mono_ns);
        }
        sent += take;
        struct timespec slp = { 0, 2500000L }; /* 2.5 ms pace (~3x RT) so background acq handoffs land cleanly even under ASan/UBSan */
        nanosleep(&slp, NULL);
    }

    free(cu8);
    gnss_rxcap_v1_fake_finish(fa->rxcap, GNSS_RXCAP_V1_TERM_EOF, NULL);
    return NULL;
}

void test_milestone1_fake_cu8_256msps_full_inav_page_decode(void)
{
    gnss_rxcap_v1_cfg_t cfg;
    gnss_rxcap_v1_cfg_init(&cfg, GNSS_RXCAP_V1_BACKEND_FAKE, GNSS_RXCAP_V1_PROFILE_CUSTOM);
    cfg.center_hz = E1B_L1_HZ;
    cfg.sample_rate_hz = 2.56e6;
    cfg.file_wire_format = GNSS_RXCAP_V1_WIRE_CU8;
    cfg.block_complex_samples = 20480; /* 8 ms = 2 E1B periods */
    cfg.ring_slots = 32;
    cfg.dc_block_enable = true;
    cfg.record_stem_path = NULL;

    gnss_rxcap_v1_t *rxcap = NULL;
    char err[256] = {0};
    TEST_ASSERT_EQUAL_INT(GNSS_RXCAP_V1_OK, gnss_rxcap_v1_open(&rxcap, &cfg, err, sizeof(err)));
    TEST_ASSERT_EQUAL_INT(GNSS_RXCAP_V1_OK, gnss_rxcap_v1_start(rxcap));

    fake_feeder_args_t fa = { .rxcap = rxcap, .prn = 12, .dopp_hz = +11500.0, .duration_s = 6.5, .inject_faults = false };
    pthread_t fth;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&fth, NULL, fake_inav_feeder_thread, &fa));

    e1b_live_opts_t opts;
    e1b_live_opts_default(&opts, GNSS_RXCAP_V1_BACKEND_FAKE);
    opts.external_rxcap = rxcap;
    opts.prns[0] = 12;
    opts.n_prns = 1;
    opts.acq_period_ms = 200;
    opts.max_handoff_age_s = 1.5;
    opts.require_confirm = true;
    opts.verbose = false;

    e1b_live_summary_t sum;
    int rc = e1b_live_run(&opts, &sum);
    pthread_join(fth, NULL);
    gnss_rxcap_v1_close(rxcap);

    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_EQUAL_UINT64(0, sum.rx_stats.recorded_pairs);
    TEST_ASSERT_EQUAL_UINT64(0, sum.rx_stats.host_dropped_pairs);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(1, sum.svs_acquired);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(1, sum.total_words_ok);
    TEST_ASSERT_EQUAL_UINT64(sum.total_words_ok, sum.total_crc_ok);
    /* Exact sample ledger reconciliation: periods * 10240 + tail == total_pairs_read */
    TEST_ASSERT_EQUAL_UINT64(sum.total_pairs_read,
                             sum.total_periods_processed * 10240ULL + sum.trailing_fragment_pairs);
    /* Verify 675 MiB allocation is eliminated */
    TEST_ASSERT_LESS_THAN_DOUBLE(80.0, sum.peak_rss_mib);
}

void test_fake_exact_gap_no_splice_and_unknown_break(void)
{
    gnss_rxcap_v1_cfg_t cfg;
    gnss_rxcap_v1_cfg_init(&cfg, GNSS_RXCAP_V1_BACKEND_FAKE, GNSS_RXCAP_V1_PROFILE_CUSTOM);
    cfg.center_hz = E1B_L1_HZ;
    cfg.sample_rate_hz = 2.56e6;
    cfg.file_wire_format = GNSS_RXCAP_V1_WIRE_CU8;
    cfg.block_complex_samples = 20480;
    cfg.ring_slots = 32;
    cfg.dc_block_enable = true;
    cfg.record_stem_path = NULL;

    gnss_rxcap_v1_t *rxcap = NULL;
    char err[256] = {0};
    TEST_ASSERT_EQUAL_INT(GNSS_RXCAP_V1_OK, gnss_rxcap_v1_open(&rxcap, &cfg, err, sizeof(err)));
    TEST_ASSERT_EQUAL_INT(GNSS_RXCAP_V1_OK, gnss_rxcap_v1_start(rxcap));

    /* 0.502 s => non-period-aligned short final block + injected EXACT_GAP + UNKNOWN_BREAK */
    fake_feeder_args_t fa = { .rxcap = rxcap, .prn = 12, .dopp_hz = -8500.0, .duration_s = 0.502, .inject_faults = true };
    pthread_t fth;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&fth, NULL, fake_inav_feeder_thread, &fa));

    e1b_live_opts_t opts;
    e1b_live_opts_default(&opts, GNSS_RXCAP_V1_BACKEND_FAKE);
    opts.external_rxcap = rxcap;
    opts.prns[0] = 12;
    opts.n_prns = 1;
    opts.acq_period_ms = 100;

    e1b_live_summary_t sum;
    int rc = e1b_live_run(&opts, &sum);
    pthread_join(fth, NULL);
    gnss_rxcap_v1_close(rxcap);

    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_EQUAL_UINT64(0, sum.rx_stats.recorded_pairs);
    TEST_ASSERT_EQUAL_UINT64(1, sum.exact_gap_events);
    TEST_ASSERT_EQUAL_UINT64(10240, sum.exact_gap_pairs);
    TEST_ASSERT_EQUAL_UINT64(1, sum.unknown_break_events);
    TEST_ASSERT_GREATER_THAN_UINT64(0, sum.trailing_fragment_pairs);
}

void test_autonomous_wls_tropo_iono_centroid_seed(void)
{
    /* Reference site (never passed to solver; only used to synthesize pseudoranges) */
    double true_llh[3] = { 32.945474 * (M_PI / 180.0), -117.218868 * (M_PI / 180.0), 30.53 };
    double true_xyz[3] = { 0.0, 0.0, 0.0 };
    llh2xyz(true_xyz, true_llh);

    /* Four well-spaced Galileo MEO geometries above true_xyz (el >= 25 deg, R = 29,600 km) */
    const double az_deg[4] = { 30.0, 125.0, 220.0, 315.0 };
    const double el_deg[4] = { 55.0, 32.0, 62.0, 38.0 };
    const double sl = sin(true_llh[0]), cl = cos(true_llh[0]);
    const double sn = sin(true_llh[1]), cn = cos(true_llh[1]);
    const double clk_bias_m = 4500.0;

    pvt_obs_t obs[4];
    memset(obs, 0, sizeof(obs));
    double cx = 0.0, cy = 0.0, cz = 0.0;
    for (int i = 0; i < 4; i++) {
        double az = az_deg[i] * (M_PI / 180.0);
        double el = el_deg[i] * (M_PI / 180.0);
        double ue = cos(el) * sin(az);
        double un = cos(el) * cos(az);
        double uu = sin(el);
        /* ENU unit vector -> ECEF unit vector */
        double ux = -sn * ue - sl * cn * un + cl * cn * uu;
        double uy =  cn * ue - sl * sn * un + cl * sn * uu;
        double uz =            cl      * un + sl      * uu;
        double range = 23500000.0;
        obs[i].sv_x = true_xyz[0] + range * ux;
        obs[i].sv_y = true_xyz[1] + range * uy;
        obs[i].sv_z = true_xyz[2] + range * uz;
        double dx = obs[i].sv_x - true_xyz[0];
        double dy = obs[i].sv_y - true_xyz[1];
        double dz = obs[i].sv_z - true_xyz[2];
        double geom = sqrt(dx*dx + dy*dy + dz*dz);
        /* Include exact Sagnac effect so WLS matches geometric truth closely */
        double sagnac = (7.2921151467e-5 / 299792458.0) * (obs[i].sv_x * true_xyz[1] - obs[i].sv_y * true_xyz[0]);
        obs[i].pr = geom + sagnac + clk_bias_m;
        obs[i].sv_dt = 0.0;
        obs[i].sv_tgd = 0.0;
        obs[i].var = 1.0;
        obs[i].is_galileo = true;
        obs[i].sys = GNSS_SYS_GAL;
        obs[i].prn = (uint32_t)(i + 1);
        cx += obs[i].sv_x; cy += obs[i].sv_y; cz += obs[i].sv_z;
    }

    double ai[3] = { 45.0, 0.2, 0.01 };
    pvt_solver_set_nequick_params(ai, 11, 120000.0);
    pvt_solver_set_enable_tropo(true);
    pvt_solver_set_enable_iono(true);

    double cn_norm = sqrt(cx*cx + cy*cy + cz*cz);
    double init_xyz[3] = { (cx / cn_norm) * 6371000.0, (cy / cn_norm) * 6371000.0, (cz / cn_norm) * 6371000.0 };
    pvt_config_t cfg = PVT_CONFIG_DEFAULT;
    cfg.init_xyz = init_xyz;
    cfg.enable_raim = true;
    cfg.enable_alt_constraint = false;

    pvt_solution_t sol;
    memset(&sol, 0, sizeof(sol));
    pvt_solve_details_v2_t det;
    memset(&det, 0, sizeof(det));
    det.struct_size = (uint32_t)sizeof(det);
    det.abi_version = PVT_SOLVE_DETAILS_V2_ABI_VERSION;
    int rc = pvt_wls_solve_v2(obs, 4, &cfg, &sol, &det);
    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_TRUE(sol.valid);
    TEST_ASSERT_EQUAL_INT32(4, det.accepted_count);
    TEST_ASSERT_EQUAL_INT32(0, det.effective_dof);
    TEST_ASSERT_EQUAL_UINT8(0u, det.pl_available);
    TEST_ASSERT_EQUAL_INT32((int32_t)PVT_IFB_NOT_APPLICABLE, det.ifb_policy);
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT32(i, det.accepted_orig_idx[i]);
    }
    double err = sqrt((sol.x - true_xyz[0]) * (sol.x - true_xyz[0]) +
                      (sol.y - true_xyz[1]) * (sol.y - true_xyz[1]) +
                      (sol.z - true_xyz[2]) * (sol.z - true_xyz[2]));
    /* Tropo + NeQuick-G delays are ~5-15 m on vacuum synthetic pseudoranges; verify finite convergence */
    TEST_ASSERT_TRUE(isfinite(err));
    TEST_ASSERT_LESS_THAN_DOUBLE(50.0, err);

    /* Restore defaults for subsequent tests */
    pvt_solver_set_enable_tropo(false);
    pvt_solver_set_enable_iono(false);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_e1b_live_defaults);
    RUN_TEST(test_sv_t_tx_gst_week_rollover);
    RUN_TEST(test_inav_iodnav_word5_health_and_bgd_e5b);
    RUN_TEST(test_batch_acq_2n_shared_fft_parity_and_symbol_flip);
    RUN_TEST(test_milestone1_fake_cu8_256msps_full_inav_page_decode);
    RUN_TEST(test_fake_exact_gap_no_splice_and_unknown_break);
    RUN_TEST(test_autonomous_wls_tropo_iono_centroid_seed);
    return UNITY_END();
}
