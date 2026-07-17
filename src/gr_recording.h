/*
 * gr_recording.h — IQ recording reader.
 *
 * Ported from gnss-rcv/src/recording.rs (byte- and bit-packed formats). The
 * PocketSDR RAW16 image-reject path is not ported in this E1-B scope.
 */
#ifndef GR_RECORDING_H
#define GR_RECORDING_H

#include <stdio.h>
#include "gr_dsp.h"

typedef enum {
    GR_IQ_2XF32 = 0,   /* interleaved float32 I/Q                       */
    GR_IQ_2XI16,       /* interleaved int16 I/Q (little-endian)         */
    GR_IQ_2XI16_BE,    /* interleaved int16 I/Q (big-endian)            */
    GR_IQ_2XI8,        /* interleaved int8 I/Q                          */
    GR_IQ_RTLSDR,      /* interleaved uint8 I/Q (rtl_sdr capture)       */
    GR_IQ_I8,          /* single int8, real-only                        */
    GR_IQ_4BIT,        /* signed 4-bit real, 2/byte (high nibble first) */
    GR_IQ_2BIT,        /* signed 2-bit real, 4/byte (LSB pair first)    */
    GR_IQ_1BIT,        /* 1-bit hard-limited real, 8/byte (MSB first)   */
    GR_IQ_UNKNOWN
} gr_iq_format_t;

/* Parse a -t format string; returns GR_IQ_UNKNOWN if unrecognized. */
gr_iq_format_t gr_iq_format_from_str(const char *s);
const char *gr_iq_format_name(gr_iq_format_t f);

typedef struct {
    FILE *fp;
    gr_iq_format_t fmt;
    double fs;             /* sample rate (Hz)                          */
    double total_sec;      /* recording duration                        */
    long pos_samples;      /* current read position, in samples (-1 = unknown) */
} gr_recording_t;

/* Open a recording. Returns 0 on success, -1 on error. */
int gr_recording_open(gr_recording_t *rec, const char *path,
                      gr_iq_format_t fmt, double fs);
void gr_recording_close(gr_recording_t *rec);

/*
 * Read `num_samples` complex samples starting at absolute sample index
 * `off_samples` into `out` (caller-allocated, >= num_samples). Seeks only when
 * the read is non-contiguous. Returns 0 on success, -1 at EOF/error.
 */
int gr_recording_read(gr_recording_t *rec, long off_samples,
                      size_t num_samples, gr_cf_t *out);

#endif /* GR_RECORDING_H */
