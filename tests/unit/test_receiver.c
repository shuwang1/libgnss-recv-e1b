#include "unity.h"
#include "receiver.h"
#include "e1b_live_engine.h"
#include "pvt_solver.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>   /* dup/dup2/close: capturing stderr around init */

void setUp(void) {}
void tearDown(void) {}

/* helper: create a minimal 2xi16 recording file */
static const char *make_temp_ishort(int n_samples) {
    static const char *path = "/tmp/test_recv.ishort";
    FILE *fp = fopen(path, "wb");
    if (!fp) return NULL;
    int16_t *buf = (int16_t *)calloc((size_t)n_samples * 2, sizeof(int16_t));
    fwrite(buf, sizeof(int16_t), (size_t)n_samples * 2, fp);
    free(buf);
    fclose(fp);
    return path;
}

/* ---- init / free lifecycle ---- */

void test_receiver_init_valid(void) {
    const char *path = make_temp_ishort(100000);
    TEST_ASSERT_NOT_NULL(path);

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 2484000.0;
    cfg.fi = 0.0;
    cfg.prns[0] = 12;
    cfg.n_prns = 1;

    e1b_receiver_t rx;
    TEST_ASSERT_EQUAL_INT(0, e1b_receiver_init(&rx, &cfg));
    TEST_ASSERT_EQUAL_INT(1, rx.n_chans);
    TEST_ASSERT_EQUAL_INT(12, rx.chans[0].prn);
    TEST_ASSERT_TRUE(rx.cfg.fs == 2484000.0);
    TEST_ASSERT_NOT_NULL(rx.window);

    e1b_receiver_free(&rx);
    remove(path);
}

void test_receiver_init_nonexistent_file(void) {
    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = "/tmp/no_such_recording_xyz.ishort";
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 2484000.0;
    cfg.prns[0] = 1;
    cfg.n_prns = 1;

    e1b_receiver_t rx;
    TEST_ASSERT_EQUAL_INT(-1, e1b_receiver_init(&rx, &cfg));
}

void test_receiver_init_enables_tropo_correction(void) {
    const char *path = make_temp_ishort(100000);
    TEST_ASSERT_NOT_NULL(path);

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 4092000.0;
    cfg.prns[0] = 12;
    cfg.n_prns = 1;

    pvt_solver_set_enable_tropo(false);
    pvt_solver_set_enable_iono(false);
    pvt_solver_set_enable_tgd(false);
    pvt_solver_set_disable_atmos(true);
    e1b_receiver_t rx;
    TEST_ASSERT_EQUAL_INT(0, e1b_receiver_init(&rx, &cfg));
    TEST_ASSERT_TRUE(pvt_solver_get_enable_tropo());
    TEST_ASSERT_TRUE(pvt_solver_get_enable_iono());
    TEST_ASSERT_TRUE(pvt_solver_get_enable_tgd());
    TEST_ASSERT_FALSE(pvt_solver_get_disable_atmos());

    e1b_receiver_free(&rx);
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tropo());
    TEST_ASSERT_FALSE(pvt_solver_get_enable_iono());
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tgd());
    TEST_ASSERT_TRUE(pvt_solver_get_disable_atmos());
    remove(path);

    pvt_solver_set_enable_tropo(true);
    pvt_solver_set_enable_iono(true);
    pvt_solver_set_enable_tgd(true);
    pvt_solver_set_disable_atmos(false);
}

void test_receiver_explicit_solver_flags_override_defaults(void) {
    const char *path = make_temp_ishort(100000);
    TEST_ASSERT_NOT_NULL(path);

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 4092000.0;
    cfg.prns[0] = 12;
    cfg.n_prns = 1;
    cfg.tropo_set = true;
    cfg.tropo_enabled = false;
    cfg.iono_set = true;
    cfg.iono_enabled = false;
    cfg.raim_set = true;
    cfg.raim_enabled = false;
    cfg.hatch_set = true;
    cfg.hatch_enabled = false;

    e1b_receiver_t rx;
    TEST_ASSERT_EQUAL_INT(0, e1b_receiver_init(&rx, &cfg));
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tropo());
    TEST_ASSERT_FALSE(pvt_solver_get_enable_iono());
    TEST_ASSERT_TRUE(rx.cfg.tropo_set);
    TEST_ASSERT_FALSE(rx.cfg.tropo_enabled);
    TEST_ASSERT_TRUE(rx.cfg.iono_set);
    TEST_ASSERT_FALSE(rx.cfg.iono_enabled);
    TEST_ASSERT_TRUE(rx.cfg.raim_set);
    TEST_ASSERT_FALSE(rx.cfg.raim_enabled);
    TEST_ASSERT_TRUE(rx.cfg.hatch_set);
    TEST_ASSERT_FALSE(rx.cfg.hatch_enabled);
    e1b_receiver_free(&rx);
    TEST_ASSERT_TRUE(pvt_solver_get_enable_tropo());
    TEST_ASSERT_TRUE(pvt_solver_get_enable_iono());
    remove(path);
}

void test_receiver_failed_init_restores_solver_globals(void) {
    pvt_solver_set_enable_tropo(false);
    pvt_solver_set_enable_iono(false);
    pvt_solver_set_enable_tgd(false);
    pvt_solver_set_disable_atmos(true);

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = "/tmp/no_such_recording_xyz.ishort";
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 4092000.0;
    cfg.prns[0] = 1;
    cfg.n_prns = 1;

    e1b_receiver_t rx;
    TEST_ASSERT_EQUAL_INT(-1, e1b_receiver_init(&rx, &cfg));
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tropo());
    TEST_ASSERT_FALSE(pvt_solver_get_enable_iono());
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tgd());
    TEST_ASSERT_TRUE(pvt_solver_get_disable_atmos());

    pvt_solver_set_enable_tropo(true);
    pvt_solver_set_enable_iono(true);
    pvt_solver_set_enable_tgd(true);
    pvt_solver_set_disable_atmos(false);
}

void test_live_opts_default_enables_hatch(void) {
    e1b_live_opts_t opts;
    memset(&opts, 0x5a, sizeof(opts));
    e1b_live_opts_default(&opts, GNSS_RXCAP_V1_BACKEND_FAKE);
    TEST_ASSERT_TRUE(opts.enable_hatch);
    TEST_ASSERT_TRUE(opts.enable_tropo);
    TEST_ASSERT_TRUE(opts.enable_iono);
}

void test_receiver_init_multi_prn(void) {
    const char *path = make_temp_ishort(100000);
    TEST_ASSERT_NOT_NULL(path);

    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 4092000.0;
    cfg.prns[0] = 1; cfg.prns[1] = 5; cfg.prns[2] = 12;
    cfg.n_prns = 3;

    e1b_receiver_t rx;
    TEST_ASSERT_EQUAL_INT(0, e1b_receiver_init(&rx, &cfg));
    TEST_ASSERT_EQUAL_INT(3, rx.n_chans);
    TEST_ASSERT_EQUAL_INT(1, rx.chans[0].prn);
    TEST_ASSERT_EQUAL_INT(5, rx.chans[1].prn);
    TEST_ASSERT_EQUAL_INT(12, rx.chans[2].prn);

    e1b_receiver_free(&rx);
    remove(path);
}

/* ---- config propagation ---- */

void test_receiver_config_copied(void) {
    const char *path = make_temp_ishort(100000);
    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 2484000.0;
    cfg.fi = 420000.0;
    cfg.invert_spectrum = true;
    cfg.verbose = true;
    cfg.skip_sec = 0.5;
    cfg.max_sec = 10.0;
    cfg.exit_on_eph = true;
    cfg.prns[0] = 9;
    cfg.n_prns = 1;

    e1b_receiver_t rx;
    e1b_receiver_init(&rx, &cfg);

    TEST_ASSERT_TRUE(rx.cfg.fi == 420000.0);
    TEST_ASSERT_TRUE(rx.cfg.invert_spectrum);
    TEST_ASSERT_TRUE(rx.cfg.verbose);
    TEST_ASSERT_TRUE(rx.cfg.exit_on_eph);
    TEST_ASSERT_TRUE(rx.cfg.max_sec == 10.0);
    /* skip_sec should align the offset to a code period */
    TEST_ASSERT_TRUE(rx.off_samples >= 0);

    e1b_receiver_free(&rx);
    remove(path);
}

/* ---- code_sp consistency ---- */

void test_receiver_code_sp(void) {
    const char *path = make_temp_ishort(100000);
    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 4092000.0;
    cfg.prns[0] = 1;
    cfg.n_prns = 1;

    e1b_receiver_t rx;
    e1b_receiver_init(&rx, &cfg);
    TEST_ASSERT_EQUAL_INT(16368, rx.code_sp);
    TEST_ASSERT_EQUAL_INT(rx.code_sp, rx.chans[0].code_sp);

    e1b_receiver_free(&rx);
    remove(path);
}

/* ---- run on empty/tiny file ---- */

void test_receiver_run_tiny_file(void) {
    /* file too small for even one code period — run should return immediately */
    const char *path = make_temp_ishort(10);
    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = 2484000.0;
    cfg.prns[0] = 1;
    cfg.n_prns = 1;

    e1b_receiver_t rx;
    e1b_receiver_init(&rx, &cfg);
    e1b_receiver_run(&rx);  /* should not crash */
    TEST_ASSERT_TRUE(rx.data_sec < 1.0);

    e1b_receiver_free(&rx);
    remove(path);
}

/* ---- B(i): sample-rate I/NAV decode conformance ----
 * The warning goes to stderr, so capture it: asserting only the status field
 * would leave the emission itself untested, which is how -v went inert. */
static const char *init_with_captured_stderr(double fs, e1b_fs_decode_status_t *status) {
    static char buf[2048];
    const char *path = make_temp_ishort(100000);
    const char *cap = "/tmp/test_recv_warn.txt";
    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.path = path;
    cfg.fmt = E1B_IQ_2XI16;
    cfg.fs = fs;
    cfg.prns[0] = 1;
    cfg.n_prns = 1;

    FILE *sink = fopen(cap, "w");
    TEST_ASSERT_NOT_NULL(sink);
    fflush(stderr);
    int saved = dup(fileno(stderr));
    dup2(fileno(sink), fileno(stderr));

    e1b_receiver_t rx;
    int rc = e1b_receiver_init(&rx, &cfg);

    fflush(stderr);
    dup2(saved, fileno(stderr));
    close(saved);
    fclose(sink);

    TEST_ASSERT_EQUAL_INT(0, rc);
    *status = rx.fs_decode_status;
    e1b_receiver_free(&rx);
    remove(path);

    sink = fopen(cap, "r");
    size_t n = sink ? fread(buf, 1, sizeof buf - 1, sink) : 0;
    buf[n] = '\0';
    if (sink) fclose(sink);
    remove(cap);
    return buf;
}

void test_receiver_fs_decode_status_matches_measurements(void) {
    e1b_fs_decode_status_t st;
    init_with_captured_stderr(4092000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    init_with_captured_stderr(4091999.999, &st);   /* what "--fs 4.092M" parses to */
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    init_with_captured_stderr(5115000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    init_with_captured_stderr(6138000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    init_with_captured_stderr(8192000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    init_with_captured_stderr(2046000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_PARTIAL, st);
    init_with_captured_stderr(2560000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    init_with_captured_stderr(3069000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_FAILED, st);
    init_with_captured_stderr(3200000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_FAILED, st);
    init_with_captured_stderr(8184000.0, &st);
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_UNMEASURED, st);
}

void test_receiver_warns_when_decode_not_validated(void) {
    e1b_fs_decode_status_t st;
    const char *out = init_with_captured_stderr(3069000.0, &st);
    TEST_ASSERT_NOT_NULL(strstr(out, "WARNING"));
    TEST_ASSERT_NOT_NULL(strstr(out, "3069000"));
    TEST_ASSERT_NOT_NULL(strstr(out, "NOT to decode I/NAV"));
    TEST_ASSERT_NOT_NULL(strstr(out, "almanac PVT path is unaffected"));
    TEST_ASSERT_NOT_NULL(strstr(out, "8.192 MS/s"));
}

void test_receiver_silent_when_decode_validated(void) {
    e1b_fs_decode_status_t st;
    const char *out = init_with_captured_stderr(4092000.0, &st);
    /* Not strlen==0: the vendored code logger writes its own DEBUG lines here and
     * this binary does not quiet it. The claim under test is the absence of the
     * rate warning, so assert exactly that. */
    TEST_ASSERT_EQUAL_INT(E1B_FS_DECODE_VALIDATED, st);
    TEST_ASSERT_NULL(strstr(out, "WARNING"));
    TEST_ASSERT_NULL(strstr(out, "I/NAV"));
}


void test_live_engine_restores_solver_globals(void) {
    pvt_solver_set_enable_tropo(false);
    pvt_solver_set_enable_iono(true);
    pvt_solver_set_enable_tgd(false);
    pvt_solver_set_disable_atmos(false);

    e1b_live_opts_t opts;
    e1b_live_opts_default(&opts, GNSS_RXCAP_V1_BACKEND_FAKE);
    opts.prns[0] = 1;
    opts.n_prns = 1;
    opts.duration_s = 0.01;
    opts.s3_jsonl_out_path = "/tmp"; /* directory path forces exporter creation failure */

    e1b_live_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    int rc = e1b_live_run(&opts, &sum);
    TEST_ASSERT_EQUAL_INT(-11, rc);
    TEST_ASSERT_TRUE(sum.terminal_rc == -11);
    TEST_ASSERT_TRUE(sum.s3_receipt_complete == false);
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tropo());
    TEST_ASSERT_TRUE(pvt_solver_get_enable_iono());
    TEST_ASSERT_FALSE(pvt_solver_get_enable_tgd());
    TEST_ASSERT_FALSE(pvt_solver_get_disable_atmos());

    pvt_solver_set_enable_tropo(true);
    pvt_solver_set_enable_iono(true);
    pvt_solver_set_enable_tgd(true);
    pvt_solver_set_disable_atmos(false);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_receiver_init_valid);
    RUN_TEST(test_receiver_init_nonexistent_file);
    RUN_TEST(test_receiver_init_enables_tropo_correction);
    RUN_TEST(test_receiver_explicit_solver_flags_override_defaults);
    RUN_TEST(test_receiver_failed_init_restores_solver_globals);
    RUN_TEST(test_live_opts_default_enables_hatch);
    RUN_TEST(test_receiver_init_multi_prn);
    RUN_TEST(test_receiver_config_copied);
    RUN_TEST(test_receiver_code_sp);
    RUN_TEST(test_receiver_run_tiny_file);
    RUN_TEST(test_receiver_fs_decode_status_matches_measurements);
    RUN_TEST(test_receiver_warns_when_decode_not_validated);
    RUN_TEST(test_receiver_silent_when_decode_validated);
    RUN_TEST(test_live_engine_restores_solver_globals);
    return UNITY_END();
}
