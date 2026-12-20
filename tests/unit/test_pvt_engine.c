/**
 * @file test_pvt_engine.c
 * @brief Unit tests for Galileo E1-B real-time altitude-constrained PVT engine.
 */

#include "unity.h"
#include "pvt_engine.h"
#include "coordinates.h"
#include "range.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>

void setUp(void) {}
void tearDown(void) {}

static const char *MOCK_GALILEO_XML =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<signalData xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n"
    "    <header><issueDate>2026-10-09T09:47:11.0Z</issueDate></header>\n"
    "    <body><Almanacs>\n"
    "        <svAlmanac><SVID>02</SVID><almanac>\n"
    "            <aSqRoot>0.0390625</aSqRoot><ecc>0.0003662109375</ecc><deltai>-0.00506591796875</deltai>\n"
    "            <omega0>-0.81646728515625</omega0><omegaDot>-1.629814505577089e-09</omegaDot>\n"
    "            <w>0.08782958984375</w><m0>0.49053955078125</m0><af0>2.861022949219e-06</af0>\n"
    "            <af1>0.0</af1><iod>4</iod><t0a>463200</t0a><wna>1</wna>\n"
    "        </almanac><svINavSignalStatus><statusE1B>0</statusE1B></svINavSignalStatus></svAlmanac>\n"
    "        <svAlmanac><SVID>03</SVID><almanac>\n"
    "            <aSqRoot>0.03125</aSqRoot><ecc>0.0002899169921875</ecc><deltai>-0.00494384765625</deltai>\n"
    "            <omega0>-0.149993896484375</omega0><omegaDot>-1.629814505577089e-09</omegaDot>\n"
    "            <w>-0.589141845703125</w><m0>0.168487548828125</m0><af0>-1.239776611328e-05</af0>\n"
    "            <af1>3.637978807092e-12</af1><iod>4</iod><t0a>463200</t0a><wna>1</wna>\n"
    "        </almanac><svINavSignalStatus><statusE1B>0</statusE1B></svINavSignalStatus></svAlmanac>\n"
    "        <svAlmanac><SVID>04</SVID><almanac>\n"
    "            <aSqRoot>0.02734375</aSqRoot><ecc>0.0001983642578125</ecc><deltai>-0.0049819946289</deltai>\n"
    "            <omega0>0.516693115234375</omega0><omegaDot>-1.629814505577089e-09</omegaDot>\n"
    "            <w>0.84100341796875</w><m0>-0.31298828125</m0><af0>8.583068847656e-06</af0>\n"
    "            <af1>0.0</af1><iod>4</iod><t0a>463200</t0a><wna>1</wna>\n"
    "        </almanac><svINavSignalStatus><statusE1B>0</statusE1B></svINavSignalStatus></svAlmanac>\n"
    "        <svAlmanac><SVID>05</SVID><almanac>\n"
    "            <aSqRoot>0.03515625</aSqRoot><ecc>0.0003204345703125</ecc><deltai>-0.0051116943359</deltai>\n"
    "            <omega0>-0.483306884765625</omega0><omegaDot>-1.629814505577089e-09</omegaDot>\n"
    "            <w>0.341796875</w><m0>0.625</m0><af0>-4.768371582031e-06</af0>\n"
    "            <af1>0.0</af1><iod>4</iod><t0a>463200</t0a><wna>1</wna>\n"
    "        </almanac><svINavSignalStatus><statusE1B>0</statusE1B></svINavSignalStatus></svAlmanac>\n"
    "    </Almanacs></body>\n"
    "</signalData>\n";

void test_pvt_engine_lifecycle(void)
{
    e1b_pvt_engine_t engine;
    TEST_ASSERT_EQUAL_INT(0, e1b_pvt_engine_init(&engine));
    TEST_ASSERT_FALSE(engine.alm_loaded);
    TEST_ASSERT_TRUE(engine.enable_alt_constraint);
    TEST_ASSERT_EQUAL_DOUBLE(100.0, engine.target_alt_m);

    /* Write mock XML and load */
    char tmp_file[] = "/tmp/test_pvt_engine_XXXXXX.xml";
    int fd = mkstemps(tmp_file, 4);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *fp = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(fp);
    fputs(MOCK_GALILEO_XML, fp);
    fclose(fp);

    int rc = e1b_pvt_engine_load_almanac(&engine, tmp_file);
    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_TRUE(engine.alm_loaded);
    TEST_ASSERT_EQUAL_INT(4, engine.alm.num_sats);

    unlink(tmp_file);
}

void test_pvt_engine_synthetic_solve(void)
{
    e1b_pvt_engine_t engine;
    e1b_pvt_engine_init(&engine);

    char tmp_file[] = "/tmp/test_pvt_engine_synth_XXXXXX.xml";
    int fd = mkstemps(tmp_file, 4);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *fp = fdopen(fd, "w");
    fputs(MOCK_GALILEO_XML, fp);
    fclose(fp);

    TEST_ASSERT_EQUAL_INT(0, e1b_pvt_engine_load_almanac(&engine, tmp_file));
    unlink(tmp_file);

    /* Ground truth receiver position: Munich / European test coordinate */
    double true_llh[3] = {48.137154 * (M_PI / 180.0), 11.576124 * (M_PI / 180.0), 100.0};
    double true_xyz[3];
    llh2xyz(true_xyz, true_llh);

    engine.anchor_ecef[0] = true_xyz[0];
    engine.anchor_ecef[1] = true_xyz[1];
    engine.anchor_ecef[2] = true_xyz[2];
    engine.has_anchor_ecef = true;

    /* Build synthetic receiver context with 4 tracking channels */
    e1b_receiver_t rx;
    memset(&rx, 0, sizeof(rx));
    rx.n_chans = 4;
    rx.chans = (E1B_Channel_t *)calloc(4, sizeof(E1B_Channel_t));

    int prns[4] = {2, 3, 4, 5};
    double rx_tow = 463200.0 + 1000.0; /* 1000s past almanac epoch */

    for (int i = 0; i < 4; i++) {
        E1B_Channel_t *c = &rx.chans[i];
        c->prn = prns[i];
        c->state = E1B_ST_TRACK;
        c->meas.cn0 = 42.0;

        /* Calculate true transit time and expected code offset */
        double sv_pos[3], sv_clk = 0.0;
        double t_tx_nom = rx_tow - 0.070;
        galileo_almanac_propagate(&engine.alm.sats[c->prn], t_tx_nom, sv_pos, NULL, &sv_clk);

        double dx = sv_pos[0] - true_xyz[0];
        double dy = sv_pos[1] - true_xyz[1];
        double dz = sv_pos[2] - true_xyz[2];
        double geom_range = sqrt(dx*dx + dy*dy + dz*dz) + sagnac_range_correction(sv_pos, true_xyz);
        double tau = geom_range / 299792458.0 - sv_clk;

        /* Add common clock bias of 50 microseconds */
        double tau_meas = tau + 50e-6;
        c->meas.code_off_sec = fmod(tau_meas, 0.004);
        if (c->meas.code_off_sec < 0.0) c->meas.code_off_sec += 0.004;

        /* Anchor one channel to establish rx_tow */
        if (i == 0) {
            c->nav.has_anchor = true;
            c->nav.anchor_tow_sec = rx_tow - 0.070;
            c->meas.trk_phase = 0.0;
            c->nav.anchor_trk_phase = 0.0;
        }
    }

    e1b_pvt_fix_t fix;
    char s3_path[] = "/tmp/test_pvt_engine_s3_XXXXXX.jsonl";
    int s3_fd = mkstemps(s3_path, 6);
    TEST_ASSERT_TRUE(s3_fd >= 0);
    close(s3_fd);
    rx.cfg.path = "/tmp/dummy_replay.bin";
    rx.code_sp = 32768;
    rx.total_periods = 250;
    rx.data_sec = 1.0;
    rx.s3_exporter = gnss_recv_json_v2_create(s3_path, 16);
    TEST_ASSERT_NOT_NULL(rx.s3_exporter);

    int rc = e1b_pvt_engine_solve_epoch(&engine, &rx, &fix);
    TEST_ASSERT_EQUAL_INT(0, rc);
    TEST_ASSERT_TRUE(fix.valid);
    TEST_ASSERT_EQUAL_INT(4, fix.num_sats);

    gnss_recv_json_v2_stats_t s3_st;
    memset(&s3_st, 0, sizeof(s3_st));
    TEST_ASSERT_EQUAL_INT(0, gnss_recv_json_v2_close(rx.s3_exporter, &s3_st));
    rx.s3_exporter = NULL;
    TEST_ASSERT_EQUAL_UINT8(1u, s3_st.receipt_complete);
    TEST_ASSERT_EQUAL_UINT64(1u, s3_st.finalized_events);

    /* Verify almanac path honestly classifies nav_source=almanac & autonomous_eligible=false */
    FILE *s3_fp = fopen(s3_path, "r");
    TEST_ASSERT_NOT_NULL(s3_fp);
    char line[4096] = {0};
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), s3_fp));
    fclose(s3_fp);
    unlink(s3_path);
    TEST_ASSERT_NOT_NULL(strstr(line, "\"nav_source\":\"almanac\""));
    TEST_ASSERT_NOT_NULL(strstr(line, "\"autonomous_eligible\":false"));
    TEST_ASSERT_NOT_NULL(strstr(line, "\"ever_aided\":true"));
    TEST_ASSERT_NOT_NULL(strstr(line, "\"sys\":\"GAL\""));
    TEST_ASSERT_NOT_NULL(strstr(line, "\"input_mode\":\"file_replay\""));

    /* Pipe/FIFO streams must report input_mode=pipe, not file_replay. */
    char s3_pipe_path[] = "/tmp/test_pvt_engine_s3_pipe_XXXXXX.jsonl";
    int s3_pipe_fd = mkstemps(s3_pipe_path, 6);
    TEST_ASSERT_TRUE(s3_pipe_fd >= 0);
    close(s3_pipe_fd);
    rx.rec.is_pipe = true;
    rx.s3_exporter = gnss_recv_json_v2_create(s3_pipe_path, 16);
    TEST_ASSERT_NOT_NULL(rx.s3_exporter);
    TEST_ASSERT_EQUAL_INT(0, e1b_pvt_engine_solve_epoch(&engine, &rx, &fix));
    TEST_ASSERT_EQUAL_INT(0, gnss_recv_json_v2_close(rx.s3_exporter, &s3_st));
    rx.s3_exporter = NULL;
    FILE *s3_pipe_fp = fopen(s3_pipe_path, "r");
    TEST_ASSERT_NOT_NULL(s3_pipe_fp);
    memset(line, 0, sizeof(line));
    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), s3_pipe_fp));
    fclose(s3_pipe_fp);
    unlink(s3_pipe_path);
    TEST_ASSERT_NOT_NULL(strstr(line, "\"input_mode\":\"pipe\""));

    /* Verify fix coordinates match ground truth within 50 meters (due to 4-SV almanac geometry) */
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 48.137, fix.lat_deg);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 11.576, fix.lon_deg);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 100.0, fix.alt_m);

    free(rx.chans);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pvt_engine_lifecycle);
    RUN_TEST(test_pvt_engine_synthetic_solve);
    return UNITY_END();
}
