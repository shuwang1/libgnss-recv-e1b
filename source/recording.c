#include "recording.h"

#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>

e1b_iq_format_t e1b_iq_format_from_str(const char *s)
{
    if (!s) return E1B_IQ_UNKNOWN;
    if (!strcmp(s, "2xf32"))       return E1B_IQ_2XF32;
    if (!strcmp(s, "cf32"))        return E1B_IQ_2XF32;
    if (!strcmp(s, "2xi16"))       return E1B_IQ_2XI16;
    if (!strcmp(s, "ci16"))        return E1B_IQ_2XI16;
    if (!strcmp(s, "2xi16-be"))    return E1B_IQ_2XI16_BE;
    if (!strcmp(s, "2xi8"))        return E1B_IQ_2XI8;
    if (!strcmp(s, "ci8"))         return E1B_IQ_2XI8;
    if (!strcmp(s, "rtlsdr-file")) return E1B_IQ_RTLSDR;
    if (!strcmp(s, "cu8"))         return E1B_IQ_RTLSDR;
    if (!strcmp(s, "i8"))          return E1B_IQ_I8;
    if (!strcmp(s, "4bit"))        return E1B_IQ_4BIT;
    if (!strcmp(s, "2bit"))        return E1B_IQ_2BIT;
    if (!strcmp(s, "1bit"))        return E1B_IQ_1BIT;
    return E1B_IQ_UNKNOWN;
}

const char *e1b_iq_format_name(e1b_iq_format_t f)
{
    switch (f) {
    case E1B_IQ_2XF32:    return "2xf32";
    case E1B_IQ_2XI16:    return "2xi16";
    case E1B_IQ_2XI16_BE: return "2xi16-be";
    case E1B_IQ_2XI8:     return "2xi8";
    case E1B_IQ_RTLSDR:   return "rtlsdr-file";
    case E1B_IQ_I8:       return "i8";
    case E1B_IQ_4BIT:     return "4bit";
    case E1B_IQ_2BIT:     return "2bit";
    case E1B_IQ_1BIT:     return "1bit";
    default:             return "unknown";
    }
}

/* Bytes per sample for the byte-aligned formats (bit-packed formats: 0). */
static size_t sample_size_bytes(e1b_iq_format_t f)
{
    switch (f) {
    case E1B_IQ_RTLSDR:   return 2;
    case E1B_IQ_I8:       return 1;
    case E1B_IQ_2XI8:     return 2;
    case E1B_IQ_2XI16:
    case E1B_IQ_2XI16_BE: return 4;
    case E1B_IQ_2XF32:    return 8;
    default:             return 0; /* bit-packed */
    }
}

int e1b_recording_open(e1b_recording_t *rec, const char *path,
                      e1b_iq_format_t fmt, double fs)
{
    memset(rec, 0, sizeof(*rec));
    if (!strcmp(path, "-")) {
        rec->fp = stdin;
        rec->pos_samples = 0;
        rec->total_sec = 0.0;
        rec->is_pipe = true;
    } else {
        rec->fp = fopen(path, "rb");
        if (!rec->fp)
            return -1;
        struct stat st;
        bool nonseekable = (fstat(fileno(rec->fp), &st) != 0) || !S_ISREG(st.st_mode);
        if (nonseekable) {
            rec->pos_samples = 0;
            rec->total_sec = 0.0;
            rec->is_pipe = true;
        } else {
            rec->pos_samples = -1;
            if (fseek(rec->fp, 0, SEEK_END) != 0) { fclose(rec->fp); rec->fp = NULL; return -1; }
            long file_size = ftell(rec->fp);
            rewind(rec->fp);

            switch (fmt) {
            case E1B_IQ_1BIT: rec->total_sec = (double)(file_size * 8) / fs; break;
            case E1B_IQ_2BIT: rec->total_sec = (double)(file_size * 4) / fs; break;
            case E1B_IQ_4BIT: rec->total_sec = (double)(file_size * 2) / fs; break;
            default:
                rec->total_sec = (double)file_size / fs / (double)sample_size_bytes(fmt);
                break;
            }
        }
    }
    rec->fmt = fmt;
    rec->fs = fs;
    return 0;
}

void e1b_recording_close(e1b_recording_t *rec)
{
    if (rec->fp && rec->fp != stdin) { fclose(rec->fp); rec->fp = NULL; }
    if (rec->read_buf) { free(rec->read_buf); rec->read_buf = NULL; rec->read_buf_cap = 0; }
}

static uint8_t *get_read_buf(e1b_recording_t *rec, size_t nbytes)
{
    if (rec->read_buf_cap < nbytes) {
        uint8_t *new_buf = (uint8_t *)realloc(rec->read_buf, nbytes);
        if (!new_buf) return NULL;
        rec->read_buf = new_buf;
        rec->read_buf_cap = nbytes;
    }
    return rec->read_buf;
}

int e1b_recording_write_sigmf_meta(const char *meta_path, const char *data_path,
                                   e1b_iq_format_t fmt, double fs, double center_freq_hz)
{
    if (!meta_path) return -1;
    FILE *f = fopen(meta_path, "w");
    if (!f) return -1;

    const char *dtype = "cf32_le";
    switch (fmt) {
    case E1B_IQ_2XF32:    dtype = "cf32_le"; break;
    case E1B_IQ_2XI16:    dtype = "ci16_le"; break;
    case E1B_IQ_2XI16_BE: dtype = "ci16_be"; break;
    case E1B_IQ_2XI8:     dtype = "ci8";     break;
    case E1B_IQ_RTLSDR:   dtype = "cu8";     break;
    case E1B_IQ_I8:       dtype = "ri8";     break;
    default:              dtype = "custom";  break;
    }

    fprintf(f, "{\n");
    fprintf(f, "  \"global\": {\n");
    fprintf(f, "    \"core:datatype\": \"%s\",\n", dtype);
    fprintf(f, "    \"core:sample_rate\": %.1f,\n", fs);
    fprintf(f, "    \"core:version\": \"1.0.0\"\n");
    fprintf(f, "  },\n");
    fprintf(f, "  \"captures\": [\n");
    fprintf(f, "    {\n");
    fprintf(f, "      \"core:sample_start\": 0,\n");
    fprintf(f, "      \"core:frequency\": %.1f\n", center_freq_hz > 0 ? center_freq_hz : 1575420000.0);
    fprintf(f, "    }\n");
    fprintf(f, "  ],\n");
    fprintf(f, "  \"annotations\": []\n");
    fprintf(f, "}\n");

    fclose(f);
    (void)data_path;
    return 0;
}

/* sign-extend a 2-bit value to [-2,1] then /2 */
static inline float dec2bit(uint8_t n) {
    int v = (n >= 2) ? (int)n - 4 : (int)n;
    return (float)v / 2.0f;
}
/* sign-extend a 4-bit nibble to [-8,7] then /8 */
static inline float dec4bit(uint8_t n) {
    int v = (n >= 8) ? (int)n - 16 : (int)n;
    return (float)v / 8.0f;
}

static int read_bitpacked(e1b_recording_t *rec, long off_samples,
                          size_t num_samples, Complex_f_t *out)
{
    int per_byte = (rec->fmt == E1B_IQ_1BIT) ? 8 : (rec->fmt == E1B_IQ_2BIT) ? 4 : 2;
    if ((off_samples % per_byte) != 0 || (num_samples % per_byte) != 0)
        return -1; /* reads must be byte-aligned; pick fs a multiple of per_byte*1000 */

    long byte_off = off_samples / per_byte;
    size_t nbytes = num_samples / per_byte;
    if (off_samples != rec->pos_samples) {
        if (rec->is_pipe || fseek(rec->fp, byte_off, SEEK_SET) != 0) return -1;
        rec->pos_samples = off_samples;
    }
    uint8_t *bytes = get_read_buf(rec, nbytes);
    if (!bytes) return -1;
    if (fread(bytes, 1, nbytes, rec->fp) != nbytes) return -1;
    rec->pos_samples += (long)num_samples;

    size_t k = 0;
    for (size_t b = 0; b < nbytes; b++) {
        uint8_t byte = bytes[b];
        if (rec->fmt == E1B_IQ_1BIT) {
            for (int bit = 7; bit >= 0; bit--)
                out[k++] = e1b_cf(((byte >> bit) & 1) ? 1.0f : -1.0f, 0.0f);
        } else if (rec->fmt == E1B_IQ_2BIT) {
            /* LSB pair first */
            for (int shift = 0; shift <= 6; shift += 2)
                out[k++] = e1b_cf(dec2bit((byte >> shift) & 0x03), 0.0f);
        } else { /* 4-bit, high nibble first */
            out[k++] = e1b_cf(dec4bit(byte >> 4), 0.0f);
            out[k++] = e1b_cf(dec4bit(byte & 0x0f), 0.0f);
        }
    }
    (void)k;
    return 0;
}

static inline int16_t rd_i16le(const uint8_t *p) { return (int16_t)(p[0] | (p[1] << 8)); }
static inline int16_t rd_i16be(const uint8_t *p) { return (int16_t)((p[0] << 8) | p[1]); }

int e1b_recording_read(e1b_recording_t *rec, long off_samples,
                      size_t num_samples, Complex_f_t *out)
{
    if (rec->fmt == E1B_IQ_1BIT || rec->fmt == E1B_IQ_2BIT || rec->fmt == E1B_IQ_4BIT)
        return read_bitpacked(rec, off_samples, num_samples, out);

    size_t ss = sample_size_bytes(rec->fmt);
    if (ss == 0) return -1;

    if (off_samples != rec->pos_samples && !rec->is_pipe) {
        if (fseek(rec->fp, off_samples * (long)ss, SEEK_SET) != 0) return -1;
        rec->pos_samples = off_samples;
    }
    size_t nbytes = ss * num_samples;
    uint8_t *bytes = get_read_buf(rec, nbytes);
    if (!bytes) return -1;
    size_t total_read = 0;
    while (total_read < nbytes) {
        size_t r = fread(bytes + total_read, 1, nbytes - total_read, rec->fp);
        if (r == 0) {
            if (feof(rec->fp) || ferror(rec->fp)) return -1;
        }
        total_read += r;
    }
    rec->pos_samples += (long)num_samples;

    double sum_i = 0.0, sum_q = 0.0;
    for (size_t i = 0; i < num_samples; i++) {
        const uint8_t *p = bytes + i * ss;
        switch (rec->fmt) {
        case E1B_IQ_RTLSDR:
            out[i] = e1b_cf(((float)p[0] - 127.3f) / 128.0f,
                           ((float)p[1] - 127.3f) / 128.0f);
            break;
        case E1B_IQ_I8:
            out[i] = e1b_cf((float)(int8_t)p[0] / 127.0f, 0.0f);
            break;
        case E1B_IQ_2XI8:
            out[i] = e1b_cf((float)(int8_t)p[0] / 127.0f,
                           (float)(int8_t)p[1] / 127.0f);
            break;
        case E1B_IQ_2XI16:
            out[i] = e1b_cf((float)rd_i16le(p)     / 32767.0f,
                           (float)rd_i16le(p + 2) / 32767.0f);
            break;
        case E1B_IQ_2XI16_BE:
            out[i] = e1b_cf((float)rd_i16be(p)     / 32767.0f,
                           (float)rd_i16be(p + 2) / 32767.0f);
            break;
        case E1B_IQ_2XF32: {
            float fi, fq;
            memcpy(&fi, p, 4);
            memcpy(&fq, p + 4, 4);
            out[i] = e1b_cf(fi, fq);
            break;
        }
        default:
            return -1;
        }
        sum_i += crealf(out[i]);
        sum_q += cimagf(out[i]);
    }

    if (rec->remove_dc && num_samples > 0) {
        float mean_i = (float)(sum_i / num_samples);
        float mean_q = (float)(sum_q / num_samples);
        rec->dc_i = 0.9f * rec->dc_i + 0.1f * mean_i;
        rec->dc_q = 0.9f * rec->dc_q + 0.1f * mean_q;
        Complex_f_t dc = rec->dc_i + rec->dc_q * I;
        for (size_t i = 0; i < num_samples; i++)
            out[i] -= dc;
    }

    return 0;
}
