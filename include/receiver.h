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
#include "gnss_cli_recv.h"
#include "gnss_recv_json.h"
#include "gnss_rtklib_bridge.h"
#include "gnss_geo_export.h"

typedef struct {
    const char *path;
    e1b_iq_format_t fmt;
    double fs;
    double fi;
    e1b_modulation_t modulation;
    bool invert_spectrum;
    int prns[64];
    int n_prns;
    double skip_sec;      /* start this far into the file          */
    double max_sec;       /* process at most this many seconds (0 = all) */
    bool exit_on_eph;     /* stop once every PRN has a valid ephemeris   */
    bool verbose;
    const char *almanac_path;  /* path to local Galileo XML almanac */
    bool download_almanac;     /* auto download latest GSC Galileo almanac */
    bool enable_alt;           /* enforce altitude constraint in almanac PVT engine */
    bool alt_constraint;       /* explicit --alt/--alt-constraint for ephemeris PVT */
    double target_alt;         /* target altitude in meters */
    int loop_filter;           /* 0 = current (K&H PLL + custom DLL), 1 = standard K&H, 2 = Tustin bilinear */
    gnss_recv_mode_t mode;          /* GNSS_RECV_MODE_POST_PROC (default) or GNSS_RECV_MODE_REALTIME */
    gnss_overflow_policy_t overflow_policy; /* GNSS_OVERFLOW_DROP_OLDEST (default), BLOCK, DROP_NEWEST */
    const char *truth;         /* Ground truth LLA string lat,lon,alt */
    double max_pos_error;      /* Accuracy gate threshold in meters (default 100.0) */
    const char *s3_jsonl_path; /* Optional S3 provenance JSONL output path (--s3-jsonl) */
    /* Solver corrections; *_set distinguishes an explicit CLI/SigMF choice
     * from zero-initialized storage, where the historical default is true. */
    bool tropo_set;
    bool tropo_enabled;
    bool iono_set;
    bool iono_enabled;
    bool raim_set;
    bool raim_enabled;
    bool hatch_set;
    bool hatch_enabled;
    bool has_rtk_bridge;
    gnss_rtk_config_t rtk_cfg;
    void *geo_exporter;
} e1b_receiver_config_t;

/* I/NAV decode conformance at a requested sample rate, measured end to end on a
 * synthetic capture (5/5 pages and 29-34 CRC-valid words per SV). Acquisition
 * and tracking are validated at every rate in these tables; only the
 * navigation-message layer differs, and the almanac PVT path does not depend on
 * it at all -- which is why this warns instead of refusing to run. */
typedef enum {
    E1B_FS_DECODE_VALIDATED = 0,  /* measured: full 5/5 decode       */
    E1B_FS_DECODE_PARTIAL,        /* measured: some SVs, some pages  */
    E1B_FS_DECODE_FAILED,         /* measured: no page decoded       */
    E1B_FS_DECODE_UNMEASURED      /* no measurement either way       */
} e1b_fs_decode_status_t;

typedef struct {
    double tow_s;
    double lat_deg;
    double lon_deg;
    double alt_m;
    double ecef[3];
    double pdop;
} e1b_json_fix_t;

#define E1B_MAX_JSON_FIXES 512

typedef struct {
    e1b_receiver_config_t cfg;
    e1b_recording_t rec;
    E1B_Channel_t *chans;
    int n_chans;
    int code_sp;
    Complex_f_t *window;   /* 2*code_sp                              */
    long off_samples;
    double data_sec;      /* stream seconds processed              */
    uint64_t total_periods; /* completed 4 ms code periods         */
    void *pvt_engine;     /* pointer to e1b_pvt_engine_t           */
    gnss_recv_json_exporter_v2_t *s3_exporter; /* S3 off-thread JSONL exporter */
    bool s3_receipt_complete;
    e1b_fs_decode_status_t fs_decode_status;  /* set by init from cfg.fs */
    e1b_json_fix_t fixes[E1B_MAX_JSON_FIXES];
    int n_fixes;
    double truth_3d_error;
    bool truth_pass;
    bool truth_evaluated;
    /* Pre-init shared-solver state restored by e1b_receiver_free(). */
    bool solver_globals_saved;
    bool saved_enable_tropo;
    bool saved_enable_iono;
    bool saved_enable_tgd;
    bool saved_disable_atmos;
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
