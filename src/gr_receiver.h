/*
 * gr_receiver.h — top-level Galileo E1-B receiver.
 *
 * Drives a set of per-PRN channels over an IQ recording (single E1-B family),
 * with acquisition-concurrency admission, then reports per-SV measurements and
 * decoded ephemerides. Scope stops at measurements + ephemeris (no position
 * solve), per the port's agreed scope.
 */
#ifndef GR_RECEIVER_H
#define GR_RECEIVER_H

#include <stdio.h>
#include <stdbool.h>
#include "gr_recording.h"
#include "gr_channel.h"

typedef struct {
    const char *path;
    gr_iq_format_t fmt;
    double fs;
    double fi;
    bool invert_spectrum;
    int prns[64];
    int n_prns;
    double skip_sec;      /* start this far into the file          */
    double max_sec;       /* process at most this many seconds (0 = all) */
    bool exit_on_eph;     /* stop once every PRN has a valid ephemeris   */
    bool verbose;
} gr_receiver_config_t;

typedef struct {
    gr_receiver_config_t cfg;
    gr_recording_t rec;
    gr_channel_t *chans;
    int n_chans;
    int code_sp;
    gr_cf_t *window;      /* 2*code_sp                              */
    long off_samples;
    double data_sec;      /* stream seconds processed              */
} gr_receiver_t;

/* Set up channels + open the recording. Returns 0 on success, -1 on error. */
int gr_receiver_init(gr_receiver_t *rx, const gr_receiver_config_t *cfg);
void gr_receiver_free(gr_receiver_t *rx);

/* Run the receiver to completion (EOF / max_sec / exit_on_eph). */
void gr_receiver_run(gr_receiver_t *rx);

/* Emit a JSON summary (fix omitted — out of scope): per-SV measurements +
 * decoded ephemerides. */
void gr_receiver_report_json(const gr_receiver_t *rx, FILE *out);
/* Human-readable per-SV table to stderr. */
void gr_receiver_report_human(const gr_receiver_t *rx, FILE *out);

#endif /* GR_RECEIVER_H */
