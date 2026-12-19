/*
 * recording.h — IQ recording reader.
 *
 * Ported from gnss-rcv/src/recording.rs (byte- and bit-packed formats). The
 * PocketSDR RAW16 image-reject path is not ported in this E1-B scope.
 */
#ifndef E1B_RECORDING_H
#define E1B_RECORDING_H

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include "dsp.h"

typedef enum {
    E1B_IQ_2XF32 = 0,   /* interleaved float32 I/Q                       */
    E1B_IQ_2XI16,       /* interleaved int16 I/Q (little-endian)         */
    E1B_IQ_2XI16_BE,    /* interleaved int16 I/Q (big-endian)            */
    E1B_IQ_2XI8,        /* interleaved int8 I/Q                          */
    E1B_IQ_RTLSDR,      /* interleaved uint8 I/Q (rtl_sdr capture)       */
    E1B_IQ_I8,          /* single int8, real-only                        */
    E1B_IQ_4BIT,        /* signed 4-bit real, 2/byte (high nibble first) */
    E1B_IQ_2BIT,        /* signed 2-bit real, 4/byte (LSB pair first)    */
    E1B_IQ_1BIT,        /* 1-bit hard-limited real, 8/byte (MSB first)   */
    E1B_IQ_UNKNOWN
} e1b_iq_format_t;

/* Parse a -t format string; returns E1B_IQ_UNKNOWN if unrecognized. */
e1b_iq_format_t e1b_iq_format_from_str(const char *s);
const char *e1b_iq_format_name(e1b_iq_format_t f);

typedef struct {
    FILE *fp;
    e1b_iq_format_t fmt;
    double fs;             /* sample rate (Hz)                          */
    double total_sec;      /* recording duration (0 for non-seekable streams) */
    long pos_samples;      /* current read position, in samples (-1 = unknown) */
    bool is_pipe;          /* stdin/FIFO/non-seekable stream, not a regular file */
    uint8_t *read_buf;     /* reusable byte read buffer */
    size_t read_buf_cap;   /* capacity of read_buf in bytes */
    bool remove_dc;        /* enable DC offset removal */
    float dc_i;            /* tracked I-channel DC offset */
    float dc_q;            /* tracked Q-channel DC offset */
} e1b_recording_t;

/* Open a recording. Returns 0 on success, -1 on error. */
int e1b_recording_open(e1b_recording_t *rec, const char *path,
                      e1b_iq_format_t fmt, double fs);
void e1b_recording_close(e1b_recording_t *rec);

/* Output SigMF metadata configuration JSON to target file path */
int e1b_recording_write_sigmf_meta(const char *meta_path, const char *data_path,
                                   e1b_iq_format_t fmt, double fs, double center_freq_hz);

/*
 * Read `num_samples` complex samples starting at absolute sample index
 * `off_samples` into `out` (caller-allocated, >= num_samples). Seeks only when
 * the read is non-contiguous. Returns 0 on success, -1 at EOF/error.
 */
int e1b_recording_read(e1b_recording_t *rec, long off_samples,
                      size_t num_samples, Complex_f_t *out);

#endif /* E1B_RECORDING_H */
