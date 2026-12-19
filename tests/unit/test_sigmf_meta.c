#include "unity.h"
#include "sigmf_meta.h"
#include <stdio.h>
#include <stdlib.h>

void setUp(void) {}
void tearDown(void) {}

static const char *write_tmp(const char *name, const char *body)
{
    static char path[256];
    snprintf(path, sizeof(path), "/tmp/%s", name);
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fputs(body, fp);
    fclose(fp);
    return path;
}

void test_sigmf_meta_constellation_cboc(void)
{
    const char *path = write_tmp("e1b_meta_const_cboc.sigmf-meta",
        "{\"global\":{\"core:datatype\":\"cu8\",\"core:sample_rate\":4092000.0,"
        "\"gnss_sim:constellations\":[{\"system\":\"GAL\",\"signals\":[\"E1B\",\"CBOC\"]}]},"
        "\"captures\":[{\"core:sample_start\":0}],\"annotations\":[]}\n");
    TEST_ASSERT_EQUAL_INT(E1B_MOD_CBOC, e1b_sigmf_detect_modulation(path));
    remove(path);
}

void test_sigmf_meta_constellation_boc11(void)
{
    const char *path = write_tmp("e1b_meta_const_boc.sigmf-meta",
        "{\"global\":{\"core:datatype\":\"ci8\",\"core:sample_rate\":8192000.0,"
        "\"gnss_sim:constellations\":[{\"system\":\"GAL\",\"signals\":[\"E1B\",\"BOC11\"]}]},"
        "\"captures\":[{\"core:sample_start\":0}],\"annotations\":[]}\n");
    TEST_ASSERT_EQUAL_INT(E1B_MOD_BOC11, e1b_sigmf_detect_modulation(path));
    remove(path);
}

void test_sigmf_meta_global_config_cboc(void)
{
    const char *path = write_tmp("e1b_meta_global_cfg.sigmf-meta",
        "{\"global\":{\"core:datatype\":\"cu8\",\"core:sample_rate\":4092000.0,"
        "\"gnss_sim:constellations\":[{\"system\":\"GAL\",\"signals\":[\"E1B\"]}],"
        "\"gnss_sim:config\":{\"modulation\":\"CBOC(6,1,1/11)\"}},"
        "\"captures\":[{\"core:sample_start\":0}],\"annotations\":[]}\n");
    TEST_ASSERT_EQUAL_INT(E1B_MOD_CBOC, e1b_sigmf_detect_modulation(path));
    remove(path);
}

void test_sigmf_meta_global_description_cboc(void)
{
    const char *path = write_tmp("e1b_meta_desc.sigmf-meta",
        "{\"global\":{\"core:datatype\":\"cu8\",\"core:sample_rate\":4092000.0,"
        "\"core:description\":\"Galileo E1B/C CBOC(6,1,1/11) Simulated Baseband I/Q\"},"
        "\"captures\":[{\"core:sample_start\":0}],\"annotations\":[]}\n");
    TEST_ASSERT_EQUAL_INT(E1B_MOD_CBOC, e1b_sigmf_detect_modulation(path));
    remove(path);
}

void test_sigmf_meta_missing_or_legacy_is_boc11(void)
{
    TEST_ASSERT_EQUAL_INT(E1B_MOD_BOC11,
                          e1b_sigmf_detect_modulation("/tmp/no_such_meta_file.sigmf-meta"));
    const char *path = write_tmp("e1b_meta_legacy.sigmf-meta",
        "{\"global\":{\"core:datatype\":\"ci8_le\",\"core:sample_rate\":8192000.0,"
        "\"core:description\":\"Galileo E1B/C BOC(1,1) Simulated Baseband I/Q\"},"
        "\"captures\":[{\"core:sample_start\":0}],\"annotations\":[]}\n");
    TEST_ASSERT_EQUAL_INT(E1B_MOD_BOC11, e1b_sigmf_detect_modulation(path));
    remove(path);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sigmf_meta_constellation_cboc);
    RUN_TEST(test_sigmf_meta_constellation_boc11);
    RUN_TEST(test_sigmf_meta_global_config_cboc);
    RUN_TEST(test_sigmf_meta_global_description_cboc);
    RUN_TEST(test_sigmf_meta_missing_or_legacy_is_boc11);
    return UNITY_END();
}
