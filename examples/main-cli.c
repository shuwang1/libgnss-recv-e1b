/*
 * gnss-recv — Galileo E1-B software receiver (C port of gnss-rcv).
 *
 * Reads an IQ recording, acquires/tracks/decodes Galileo E1-B, and reports
 * per-SV measurements and decoded ephemerides. Positioning is out of scope
 * (emit measurements + ephemeris for an external solver).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "receiver.h"
#include "logger.h"   /* libgnss-util logging */
#include "galileo_almanac.h"
#include "pvt_engine.h"
#include "gnss_cli_recv.h"

/* Receiver-specific flags not in the universal table */
static bool s_invert_spectrum = false;
static bool s_exit_on_eph = false;
static const char *s_legacy_format = NULL;

static int e1b_custom_handler(int flag, const char *long_name,
                              const char *value, void *user_data)
{
    (void)user_data;
    if (flag == 'x') {
        s_exit_on_eph = true;
        return 0;
    }
    if (flag == 't') {
        if (!value) return 1;
        s_legacy_format = value;
        return 0;
    }
    if (long_name && strcmp(long_name, "invert") == 0) {
        s_invert_spectrum = true;
        return 0;
    }
    return 1; /* reject unknown flags */
}

static void usage(const char *prog)
{
    gnss_cli_recv_print_usage(prog);
    fprintf(stderr,
        "\nrecv-e1b-specific options:\n"
        "  --invert        Recording spectrum is inverted (high-side LO)\n"
        "  -x              Exit once every requested PRN has a valid ephemeris\n"
        "\n"
        "Notes:\n"
        "  -F/--format accepts: 2xf32|2xi16|2xi16-be|2xi8|rtlsdr-file|i8|4bit|2bit|1bit\n"
        "  -P/--prns restricts to specific Galileo PRNs (default 1..36)\n"
        "  -o/--json writes JSON summary (- = stdout)\n");
}

int main(int argc, char **argv)
{
    e1b_receiver_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.fmt = E1B_IQ_2XF32;
    cfg.fs = 4.092e6;
    cfg.fi = 0.0;
    cfg.enable_alt = true;
    cfg.target_alt = 100.0;
    const char *json_path = NULL;
    bool have_fmt = false;

    /* Parse command-line arguments using shared receiver CLI parser */
    gnss_cli_recv_args_t args;
    s_invert_spectrum = false;
    s_exit_on_eph = false;
    s_legacy_format = NULL;

    int rc = gnss_cli_recv_parse(argc, argv, &args, e1b_custom_handler, NULL);
    if (rc == 1) { usage(argv[0]); return 0; }  /* -h/--help */
    if (rc < 0)  { usage(argv[0]); return 2; }  /* error */

    /* Map parsed arguments to receiver config */
    if (args.file_set)
        cfg.path = args.file;
    if (args.format_set) {
        cfg.fmt = e1b_iq_format_from_str(args.format);
        have_fmt = true;
    } else if (s_legacy_format) {
        cfg.fmt = e1b_iq_format_from_str(s_legacy_format);
        have_fmt = true;
    } else if (args.format[0] != '\0') {
        cfg.fmt = e1b_iq_format_from_str(args.format);
        if (cfg.fmt != E1B_IQ_UNKNOWN) have_fmt = true;
    }
    if (args.fs_set)
        cfg.fs = args.fs;
    if (args.fi_set)
        cfg.fi = args.fi;
    if (args.skip_sec_set)
        cfg.skip_sec = args.skip_sec;
    if (args.num_sec_set)
        cfg.max_sec = args.num_sec;
    if (args.verbose)
        cfg.verbose = true;
    if (args.json_set)
        json_path = args.json;
    if (args.download_almanac)
        cfg.download_almanac = true;
    if (args.almanac_set)
        cfg.almanac_path = args.almanac;
    if (args.alt_set) {
        cfg.enable_alt = true;
        cfg.target_alt = args.alt;
    }
    if (args.prns_set) {
        cfg.n_prns = args.num_prns;
        for (int i = 0; i < args.num_prns; i++)
            cfg.prns[i] = args.prns[i];
    }
    if (args.mode_set)
        cfg.mode = args.mode;
    if (args.overflow_policy_set)
        cfg.overflow_policy = args.overflow_policy;
    if (args.truth_set && args.truth[0] != '\0')
        cfg.truth = args.truth;
    if (args.max_pos_error_set && args.max_pos_error > 0.0)
        cfg.max_pos_error = args.max_pos_error;

    cfg.has_rtk_bridge = gnss_rtk_config_init(
        &cfg.rtk_cfg,
        GNSS_RTK_SYS_GAL,
        args.obs_out_fmt_set ? args.obs_out_fmt : "",
        args.rinex_obs_set   ? args.rinex_obs   : "",
        args.rinex_nav_set   ? args.rinex_nav   : "",
        args.rtcm_out_set    ? args.rtcm_out    : "",
        args.rtcm_msm_set    ? args.rtcm_msm    : 7,
        args.rtklib_mode_set ? args.rtklib_mode : "",
        args.rtk_base_set    ? args.rtk_base    : "",
        args.obs_rate_set    ? args.obs_rate    : 1.0,
        args.elevation_set   ? args.elevation   : 10.0
    );

    gnss_geo_exporter_t geo_exp;
    gnss_geo_exporter_init(&geo_exp, "GAL", "E1B");
    gnss_geo_exporter_configure_from_cli(&geo_exp, &args);
    cfg.geo_exporter = gnss_geo_exporter_has_sinks(&geo_exp) ? &geo_exp : NULL;

    /* Apply receiver-specific flags from custom handler */
    cfg.invert_spectrum = s_invert_spectrum;
    cfg.exit_on_eph = s_exit_on_eph;

    if (cfg.download_almanac && !cfg.path) {
        galileo_almanac_t alm;
        int alm_rc = galileo_almanac_download_and_load(NULL, &alm);
        if (alm_rc == 0) {
            fprintf(stdout, "Successfully downloaded Galileo almanac: %d satellites from '%s'\n",
                    alm.num_sats, alm.file_path);
            return 0;
        } else {
            fprintf(stderr, "Failed to download Galileo almanac (status %d)\n", alm_rc);
            return 1;
        }
    }

    if (!cfg.path || !have_fmt) { usage(argv[0]); return 2; }
    if (cfg.fmt == E1B_IQ_UNKNOWN) { fprintf(stderr, "unknown -F format\n"); return 2; }

    /* logger_set_quiet() gates every level (logger.c), so a global quiet here
     * made the documented -v LOCK/LOST/TRCK output inert. Filter libgnss-codes'
     * DEBUG spam by level instead of silencing the whole logger. */
    if (cfg.verbose) logger_set_level(GNSS_LOG_LEVEL_INFO);
    else           logger_set_quiet(true);

    if (cfg.n_prns == 0)
        for (int p = 1; p <= 36; p++) cfg.prns[cfg.n_prns++] = p;

    e1b_receiver_t rx;
    if (e1b_receiver_init(&rx, &cfg) != 0) {
        fprintf(stderr, "failed to initialize receiver (open '%s'?)\n", cfg.path);
        return 1;
    }
    fprintf(stderr, "file: %s  %s  fs=%.3fMHz fi=%.3fMHz  %.1f s  %d PRNs\n",
            cfg.path, e1b_iq_format_name(cfg.fmt), cfg.fs / 1e6, cfg.fi / 1e6,
            rx.rec.total_sec, cfg.n_prns);
    if (json_path && strcmp(json_path, "-") != 0) {
        printf("Duration: %d ms (%.2f s)\n", (int)(rx.rec.total_sec * 1000.0 + 0.5), rx.rec.total_sec);
    }

    e1b_receiver_run(&rx);
    if (cfg.geo_exporter) {
        gnss_geo_exporter_finalize((gnss_geo_exporter_t *)cfg.geo_exporter);
    }
    gnss_geo_exporter_free(&geo_exp);
    e1b_receiver_report_human(&rx, stderr);

    if (json_path) {
        if (!strcmp(json_path, "-")) {
            e1b_receiver_report_json(&rx, stdout);
        } else {
            FILE *jf = fopen(json_path, "w");
            if (jf) { e1b_receiver_report_json(&rx, jf); fclose(jf); }
            else fprintf(stderr, "could not open json '%s'\n", json_path);
        }
    }

    e1b_receiver_free(&rx);
    return 0;
}
