#include "unity.h"
#include "receiver.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_receiver_init_valid);
    RUN_TEST(test_receiver_init_nonexistent_file);
    RUN_TEST(test_receiver_init_multi_prn);
    RUN_TEST(test_receiver_config_copied);
    RUN_TEST(test_receiver_code_sp);
    RUN_TEST(test_receiver_run_tiny_file);
    return UNITY_END();
}
