/*
 * receiver.h — top-level Galileo E1-B receiver.
 *
 * Drives a set of per-PRN channels over an IQ recording (single E1-B family),
 * with acquisition-concurrency admission, then reports per-SV measurements and
 * decoded ephemerides. Scope stops at measurements + ephemeris (no position
 * solve), per the port's agreed scope.
 */
#ifndef E1B_RECEIVER_H
#define E1B_RECEIVER_H

#include <stdio.h>
#include <stdbool.h>
#include "recording.h"
#include "channel.h"

typedef struct {
    const char *path;
    e1b_iq_format_t fmt;
    double fs;
    double fi;
    bool invert_spectrum;
    int prns[64];
    int n_prns;
    double skip_sec;      /* start this far into the file          */
    double max_sec;       /* process at most this many seconds (0 = all) */
    bool exit_on_eph;     /* stop once every PRN has a valid ephemeris   */
    bool verbose;
    const char *almanac_path;  /* path to local Galileo XML almanac */
    bool download_almanac;     /* auto download latest GSC Galileo almanac */
    bool enable_alt;           /* enforce altitude constraint */
    double target_alt;         /* target altitude in meters */
} e1b_receiver_config_t;

typedef struct {
    e1b_receiver_config_t cfg;
    e1b_recording_t rec;
    E1B_Channel_t *chans;
    int n_chans;
    int code_sp;
    Complex_f_t *window;   /* 2*code_sp                              */
    long off_samples;
    double data_sec;      /* stream seconds processed              */
    void *pvt_engine;     /* pointer to e1b_pvt_engine_t           */
} e1b_receiver_t;

/* Set up channels + open the recording. Returns 0 on success, -1 on error. */
int e1b_receiver_init(e1b_receiver_t *rx, const e1b_receiver_config_t *cfg);
void e1b_receiver_free(e1b_receiver_t *rx);

/* Run the receiver to completion (EOF / max_sec / exit_on_eph). */
void e1b_receiver_run(e1b_receiver_t *rx);

/* Emit a JSON summary (fix omitted — out of scope): per-SV measurements +
 * decoded ephemerides. */
void e1b_receiver_report_json(const e1b_receiver_t *rx, FILE *out);
/* Human-readable per-SV table to stderr. */
void e1b_receiver_report_human(const e1b_receiver_t *rx, FILE *out);

#endif /* E1B_RECEIVER_H */
