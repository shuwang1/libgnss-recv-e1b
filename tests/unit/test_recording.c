#include "unity.h"
#include "recording.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

void setUp(void) {}
void tearDown(void) {}

/* ---- format parsing ---- */

void test_format_from_str(void) {
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XF32,    e1b_iq_format_from_str("2xf32"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XF32,    e1b_iq_format_from_str("cf32"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XI16,    e1b_iq_format_from_str("2xi16"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XI16,    e1b_iq_format_from_str("ci16"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XI16_BE, e1b_iq_format_from_str("2xi16-be"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XI8,     e1b_iq_format_from_str("2xi8"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2XI8,     e1b_iq_format_from_str("ci8"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_RTLSDR,   e1b_iq_format_from_str("rtlsdr-file"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_RTLSDR,   e1b_iq_format_from_str("cu8"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_I8,       e1b_iq_format_from_str("i8"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_4BIT,     e1b_iq_format_from_str("4bit"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_2BIT,     e1b_iq_format_from_str("2bit"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_1BIT,     e1b_iq_format_from_str("1bit"));
}

void test_format_from_str_unknown(void) {
    TEST_ASSERT_EQUAL_INT(E1B_IQ_UNKNOWN, e1b_iq_format_from_str("garbage"));
    TEST_ASSERT_EQUAL_INT(E1B_IQ_UNKNOWN, e1b_iq_format_from_str(""));
}

void test_format_name_roundtrip(void) {
    for (int f = E1B_IQ_2XF32; f < E1B_IQ_UNKNOWN; f++) {
        const char *name = e1b_iq_format_name((e1b_iq_format_t)f);
        TEST_ASSERT_NOT_NULL(name);
        TEST_ASSERT_EQUAL_INT(f, e1b_iq_format_from_str(name));
    }
}

/* ---- file read round-trip (2xi16, normalised by 32767) ---- */

void test_recording_read_2xi16(void) {
    const char *path = "/tmp/test_rec_2xi16.bin";
    const int N = 16;
    int16_t raw[N * 2];
    for (int i = 0; i < N * 2; i++)
        raw[i] = (int16_t)(i * 100 - 800);

    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fwrite(raw, sizeof(int16_t), N * 2, fp);
    fclose(fp);

    e1b_recording_t rec;
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_open(&rec, path, E1B_IQ_2XI16, 1e6));

    Complex_f_t out[N];
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_read(&rec, 0, N, out));

    for (int i = 0; i < N; i++) {
        float exp_re = (float)raw[2*i]   / 32767.0f;
        float exp_im = (float)raw[2*i+1] / 32767.0f;
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, exp_re, crealf(out[i]));
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, exp_im, cimagf(out[i]));
    }

    e1b_recording_close(&rec);
    remove(path);
}

/* ---- file read round-trip (2xf32) ---- */

void test_recording_read_2xf32(void) {
    const char *path = "/tmp/test_rec_2xf32.bin";
    const int N = 8;
    float raw[N * 2];
    for (int i = 0; i < N * 2; i++)
        raw[i] = (float)i * 0.5f - 2.0f;

    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fwrite(raw, sizeof(float), N * 2, fp);
    fclose(fp);

    e1b_recording_t rec;
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_open(&rec, path, E1B_IQ_2XF32, 2e6));

    Complex_f_t out[N];
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_read(&rec, 0, N, out));

    for (int i = 0; i < N; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1e-6f, raw[2*i],   crealf(out[i]));
        TEST_ASSERT_FLOAT_WITHIN(1e-6f, raw[2*i+1], cimagf(out[i]));
    }

    e1b_recording_close(&rec);
    remove(path);
}

void test_recording_open_nonexistent(void) {
    e1b_recording_t rec;
    TEST_ASSERT_EQUAL_INT(-1, e1b_recording_open(&rec, "/tmp/no_such_file_xyz.bin",
                                                 E1B_IQ_2XI16, 1e6));
}

void test_recording_named_fifo_stream(void) {
    const char *path = "/tmp/test_rec_fifo_12345.fifo";
    const int N = 16;
    int16_t raw[N * 2];
    for (int i = 0; i < N * 2; i++)
        raw[i] = (int16_t)(i * 50 - 400);

    unlink(path);
    TEST_ASSERT_EQUAL_INT(0, mkfifo(path, 0600));
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        int fd = open(path, O_WRONLY);
        if (fd < 0) _exit(1);
        ssize_t wr = write(fd, raw, sizeof(raw));
        close(fd);
        _exit(wr == (ssize_t)sizeof(raw) ? 0 : 1);
    }

    e1b_recording_t rec;
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_open(&rec, path, E1B_IQ_2XI16, 1e6));
    TEST_ASSERT_TRUE(rec.is_pipe);
    TEST_ASSERT_EQUAL_INT64(0, rec.pos_samples);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, rec.total_sec);

    Complex_f_t out[N];
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_read(&rec, 0, 8, out));
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_read(&rec, 8, 8, out + 8));
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, (float)raw[2*i] / 32767.0f, crealf(out[i]));
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, (float)raw[2*i+1] / 32767.0f, cimagf(out[i]));
    }
    e1b_recording_close(&rec);
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE(WIFEXITED(status));
    TEST_ASSERT_EQUAL_INT(0, WEXITSTATUS(status));
    remove(path);
}


void test_recording_read_cu8_and_meta(void) {
    const char *path = "/tmp/test_rec_cu8.bin";
    const char *meta = "/tmp/test_rec_cu8.sigmf-meta";
    const int N = 16;
    uint8_t raw[N * 2];
    for (int i = 0; i < N * 2; i++)
        raw[i] = (uint8_t)(i * 7 + 3);

    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    fwrite(raw, 1, sizeof(raw), fp);
    fclose(fp);

    e1b_recording_t rec;
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_open(&rec, path, E1B_IQ_RTLSDR, 2e6));
    Complex_f_t out[N];
    TEST_ASSERT_EQUAL_INT(0, e1b_recording_read(&rec, 0, N, out));
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, ((float)raw[2*i] - 127.3f) / 128.0f,
                                 crealf(out[i]));
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, ((float)raw[2*i+1] - 127.3f) / 128.0f,
                                 cimagf(out[i]));
    }
    e1b_recording_close(&rec);
    remove(path);

    TEST_ASSERT_EQUAL_INT(0, e1b_recording_write_sigmf_meta(meta, path,
                                                            E1B_IQ_RTLSDR,
                                                            4092000.0,
                                                            1575420000.0));
    FILE *mf = fopen(meta, "rb");
    TEST_ASSERT_NOT_NULL(mf);
    char buf[512] = {0};
    size_t nr = fread(buf, 1, sizeof(buf) - 1, mf);
    fclose(mf);
    TEST_ASSERT_GREATER_THAN(0, (int)nr);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"core:datatype\": \"cu8\""));
    remove(meta);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_format_from_str);
    RUN_TEST(test_format_from_str_unknown);
    RUN_TEST(test_format_name_roundtrip);
    RUN_TEST(test_recording_read_2xi16);
    RUN_TEST(test_recording_read_2xf32);
    RUN_TEST(test_recording_open_nonexistent);
    RUN_TEST(test_recording_named_fifo_stream);
    RUN_TEST(test_recording_read_cu8_and_meta);
    return UNITY_END();
}
