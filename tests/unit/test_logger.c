#include "unity.h"
#include "logger.h"
#include <string.h>
#include <stdio.h>

void setUp(void) {}
void tearDown(void) {
    logger_close();
    gnss_log_set_callback(NULL, NULL);
}

/* ---- logger_init / level filtering ---- */

void test_logger_init_no_crash(void) {
    logger_init(LOG_DEBUG);
    logger_init(LOG_INFO);
    logger_init(LOG_WARN);
    logger_init(LOG_ERROR);
    TEST_ASSERT_TRUE(1); /* reached without crash */
}

void test_log_msg_no_crash(void) {
    logger_init(LOG_DEBUG);
    LOG_D("debug %d", 1);
    LOG_I("info %d", 2);
    LOG_W("warn %d", 3);
    LOG_E("error %d", 4);
    TEST_ASSERT_TRUE(1);
}

void test_log_msg_suppressed_below_level(void) {
    /* at ERROR level, only LOG_E should produce output;
     * we can't easily capture stderr, but verify no crash */
    logger_init(LOG_ERROR);
    LOG_D("suppressed debug");
    LOG_I("suppressed info");
    LOG_W("suppressed warn");
    LOG_E("visible error");
    TEST_ASSERT_TRUE(1);
}

/* ---- sim time ---- */

void test_logger_sim_time(void) {
    logger_init(LOG_INFO);
    logger_set_sim_time(42.5);
    LOG_I("sim time test");
    logger_set_sim_time(-1.0);  /* disable sim time display */
    LOG_I("no sim time");
    TEST_ASSERT_TRUE(1);
}

/* ---- file mirroring ---- */

void test_logger_file_mirror(void) {
    const char *path = "/tmp/test_logger_mirror.log";
    logger_init(LOG_INFO);
    TEST_ASSERT_EQUAL_INT(0, logger_set_file(path, LOG_INFO));
    LOG_I("mirrored message");
    LOG_W("warning to file");
    logger_close();

    /* verify the file was written */
    FILE *fp = fopen(path, "r");
    TEST_ASSERT_NOT_NULL(fp);
    char buf[512];
    int found_info = 0, found_warn = 0;
    while (fgets(buf, sizeof(buf), fp)) {
        if (strstr(buf, "mirrored message")) found_info = 1;
        if (strstr(buf, "warning to file")) found_warn = 1;
    }
    fclose(fp);
    remove(path);
    TEST_ASSERT_TRUE(found_info);
    TEST_ASSERT_TRUE(found_warn);
}

void test_logger_file_invalid_path(void) {
    TEST_ASSERT_EQUAL_INT(-1, logger_set_file("/nonexistent_dir/foo.log", LOG_DEBUG));
}

/* ---- semantic macros ---- */

void test_semantic_macros_no_crash(void) {
    logger_init(LOG_DEBUG);
    LOG_ACQ(12, -800.0, 42.5);
    LOG_TRK(12, 0.003);
    TEST_ASSERT_TRUE(1);
}

/* ---- gnss_log callback system ---- */

static int cb_count;
static gnss_log_level_t cb_last_level;
static char cb_last_msg[256];

static void test_callback(void *userdata, gnss_log_level_t level, const char *msg) {
    (void)userdata;
    cb_count++;
    cb_last_level = level;
    strncpy(cb_last_msg, msg, sizeof(cb_last_msg) - 1);
    cb_last_msg[sizeof(cb_last_msg) - 1] = '\0';
}

void test_gnss_log_callback_receives(void) {
    cb_count = 0;
    gnss_log_set_level(GNSS_LOG_LEVEL_DEBUG);
    gnss_log_set_callback(test_callback, NULL);

    GNSS_LOGI("hello %d", 42);
    TEST_ASSERT_EQUAL_INT(1, cb_count);
    TEST_ASSERT_EQUAL_INT(GNSS_LOG_LEVEL_INFO, cb_last_level);
    TEST_ASSERT_EQUAL_STRING("hello 42", cb_last_msg);
}

void test_gnss_log_level_filtering(void) {
    cb_count = 0;
    gnss_log_set_level(GNSS_LOG_LEVEL_ERROR);
    gnss_log_set_callback(test_callback, NULL);

    GNSS_LOGD("suppressed");
    GNSS_LOGI("suppressed");
    GNSS_LOGW("suppressed");
    TEST_ASSERT_EQUAL_INT(0, cb_count);

    GNSS_LOGE("visible");
    TEST_ASSERT_EQUAL_INT(1, cb_count);
    TEST_ASSERT_EQUAL_INT(GNSS_LOG_LEVEL_ERROR, cb_last_level);
}

void test_gnss_log_null_callback(void) {
    gnss_log_set_callback(NULL, NULL);
    gnss_log_set_level(GNSS_LOG_LEVEL_TRACE);
    GNSS_LOGI("no crash with NULL callback");
    TEST_ASSERT_TRUE(1);
}

void test_gnss_log_userdata(void) {
    int marker = 0;
    cb_count = 0;
    gnss_log_set_level(GNSS_LOG_LEVEL_DEBUG);
    gnss_log_set_callback(test_callback, &marker);
    GNSS_LOGD("test");
    TEST_ASSERT_EQUAL_INT(1, cb_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_logger_init_no_crash);
    RUN_TEST(test_log_msg_no_crash);
    RUN_TEST(test_log_msg_suppressed_below_level);
    RUN_TEST(test_logger_sim_time);
    RUN_TEST(test_logger_file_mirror);
    RUN_TEST(test_logger_file_invalid_path);
    RUN_TEST(test_semantic_macros_no_crash);
    RUN_TEST(test_gnss_log_callback_receives);
    RUN_TEST(test_gnss_log_level_filtering);
    RUN_TEST(test_gnss_log_null_callback);
    RUN_TEST(test_gnss_log_userdata);
    return UNITY_END();
}
