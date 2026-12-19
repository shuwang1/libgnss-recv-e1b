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
#include <math.h>

#include "receiver.h"
#include "e1b_live_engine.h"
#include "logger.h"   /* libgnss-util logging */
#include "galileo_almanac.h"
#include "pvt_engine.h"
#include "gnss_cli_recv.h"
#include "config_parser.h"

/* Receiver-specific flags not in the universal table */
static bool s_invert_spectrum = false;
static bool s_exit_on_eph = false;
static const char *s_legacy_format = NULL;
static bool s_no_bias_tee = false;
static bool s_gain_set = false;
static double s_gain_db = 49.6;
static bool s_max_dopp_set = false;
static double s_max_dopp_hz = 12000.0;
static bool s_acq_ms_set = false;
static int s_acq_ms = 20;
static bool s_ppm_set = false;
static int s_ppm = 0;
static bool s_record_rejected = false;
static const char *s_s3_jsonl_path = NULL;
static double s_filter_bw_hz = 0.0;
static bool s_modulation_set = false;
static e1b_modulation_t s_modulation = E1B_MOD_BOC11;

static e1b_modulation_t sigmf_modulation(const char *path)
{
    Sigmf_Meta_Config_t meta;
    memset(&meta, 0, sizeof(meta));
    if (!path || !path[0] || !parse_simulation_config(path, &meta))
        return E1B_MOD_BOC11;
    for (int c = 0; c < meta.num_constellations; c++) {
        for (int s = 0; s < meta.constellations[c].num_signals; s++) {
            const char *sig = meta.constellations[c].signals[s];
            if (strstr(sig, "CBOC") || strstr(sig, "cboc"))
                return E1B_MOD_CBOC;
        }
    }
    return E1B_MOD_BOC11;
}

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
    if (long_name && strcmp(long_name, "no-bias-tee") == 0) {
        s_no_bias_tee = true;
        return 0;
    }
    if (long_name && strcmp(long_name, "gain") == 0) {
        if (!value) return 1;
        s_gain_db = atof(value);
        s_gain_set = true;
        return 0;
    }
    if (long_name && strcmp(long_name, "max-doppler") == 0) {
        if (!value) return 1;
        s_max_dopp_hz = atof(value);
        s_max_dopp_set = true;
        return 0;
    }
    if (long_name && strcmp(long_name, "acq-ms") == 0) {
        if (!value) return 1;
        s_acq_ms = atoi(value);
        s_acq_ms_set = true;
        return 0;
    }
    if (long_name && strcmp(long_name, "ppm") == 0) {
        if (!value) return 1;
        s_ppm = atoi(value);
        s_ppm_set = true;
        return 0;
    }
    if (long_name && strcmp(long_name, "record") == 0) {
        s_record_rejected = true;
        return 0;
    }
    if (long_name && (strcmp(long_name, "s3-jsonl") == 0 || strcmp(long_name, "jsonl") == 0)) {
        if (!value) return 1;
        s_s3_jsonl_path = value;
        return 0;
    }
    if (long_name && strcmp(long_name, "filter-bw") == 0) {
        if (!value) return 1;
        s_filter_bw_hz = gnss_cli_parse_hz(value);
        return 0;
    }
    if (long_name && strcmp(long_name, "modulation") == 0) {
        if (!value) return 1;
        if (strcmp(value, "cboc") == 0 || strcmp(value, "CBOC") == 0) {
            s_modulation = E1B_MOD_CBOC;
            s_modulation_set = true;
        } else if (strcmp(value, "boc11") == 0 || strcmp(value, "boc1") == 0 ||
                   strcmp(value, "BOC11") == 0) {
            s_modulation = E1B_MOD_BOC11;
            s_modulation_set = true;
        } else if (strcmp(value, "auto") == 0) {
            s_modulation_set = false;
        } else {
            return 1;
        }
        return 0;
    }
    return 1; /* reject unknown flags */
}

static void usage(const char *prog)
{
    gnss_cli_recv_print_usage(prog);
    fprintf(stderr,
        "\nrecv-e1b-specific options:\n"
        "  --invert           Recording spectrum is inverted (high-side LO)\n"
        "  -x                 Exit once every requested PRN has a valid ephemeris\n"
        "  --bias-tee         Enable active antenna Bias-T (default ON for -R rtlsdr)\n"
        "  --no-bias-tee      Disable active antenna Bias-T in live mode\n"
        "  --gain <dB>        Manual RTL-SDR RF gain in dB (default 49.6 dB)\n"
        "  --max-doppler <Hz> Cold-start Doppler search span (default 12000 Hz)\n"
        "  --acq-ms <ms>      Acquisition snapshot duration (default 20 ms = 4 periods)\n"
        "  --ppm <ppm>        RTL-SDR crystal PPM correction (default 0)\n"
        "  --filter-bw <Hz>   Optional HackRF analog baseband filter bandwidth\n"
        "  --s3-jsonl <path>  Write S3 off-thread provenance JSONL stream (gnss_recv_json_v2)\n"
        "  --modulation <m>   E1-B modulation: boc11 (default), cboc, or auto\n"
        "\n"
        "Live zero-cache RTL-SDR example:\n"
        "  %s -M realtime -R rtlsdr -U 0 --fs 2560000 --bias-tee --num-sec 90 -o live90s.json\n"
        "\n"
        "Notes:\n"
        "  -F/--format accepts: 2xf32|2xi16|2xi16-be|2xi8|rtlsdr-file|i8|4bit|2bit|1bit\n"
        "  -P/--prns restricts to specific Galileo PRNs (default 1..36)\n"
        "  -o/--json writes JSON summary (- = stdout)\n", prog);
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
    s_no_bias_tee = false;
    s_gain_set = false;
    s_gain_db = 49.6;
    s_max_dopp_set = false;
    s_max_dopp_hz = 12000.0;
    s_acq_ms_set = false;
    s_acq_ms = 20;
    s_ppm_set = false;
    s_ppm = 0;
    s_record_rejected = false;
    s_s3_jsonl_path = NULL;
    s_filter_bw_hz = 0.0;

    int rc = gnss_cli_recv_parse(argc, argv, &args, e1b_custom_handler, NULL);
    if (rc == 1) { usage(argv[0]); return 0; }  /* -h/--help */
    if (rc < 0)  { usage(argv[0]); return 2; }  /* error */

    /* Reject ambiguous simultaneous file + live hardware, -M post-proc with live HW, or --record */
    bool is_live_hw = args.usb.rf_hw_set ||
                      args.usb.rf_hw == GNSS_RF_HW_HACKRF ||
                      args.usb.rf_hw == GNSS_RF_HW_RTLSDR ||
                      args.transport_type == GNSS_TRANSPORT_HACKRF ||
                      args.transport_type == GNSS_TRANSPORT_RTLSDR;
    if (is_live_hw && (args.file_set || args.optind < argc)) {
        fprintf(stderr, "error: cannot combine -f/--file or positional input with live hardware -R/--rf-hw\n");
        return 2;
    }
    if (is_live_hw && args.mode_set && args.mode == GNSS_RECV_MODE_POST_PROC) {
        fprintf(stderr, "error: -M post-proc conflicts with live hardware -R/--rf-hw (use -M realtime)\n");
        return 2;
    }
    if (is_live_hw && s_record_rejected) {
        fprintf(stderr, "error: --record is prohibited in zero-cache live validation mode\n");
        return 2;
    }

    /* Native zero-cache live SDR route: -M realtime -R rtlsdr|hackrf (no -f) */
    if (args.usb.rf_hw_set &&
        (args.usb.rf_hw == GNSS_RF_HW_RTLSDR || args.usb.rf_hw == GNSS_RF_HW_HACKRF)) {
        gnss_rxcap_v1_backend_t backend = (args.usb.rf_hw == GNSS_RF_HW_HACKRF)
            ? GNSS_RXCAP_V1_BACKEND_HACKRF : GNSS_RXCAP_V1_BACKEND_RTLSDR;
        e1b_live_opts_t lopts;
        e1b_live_opts_default(&lopts, backend);
        if (args.usb.port_set && args.usb.port_spec[0] != '\0') {
            lopts.device = args.usb.port_spec;
        }
        if (args.fs_set && args.fs > 0.0) {
            lopts.sampling_freq = args.fs;
        } else if (args.usb.sample_rate_set && args.usb.sample_rate > 0.0) {
            lopts.sampling_freq = args.usb.sample_rate;
        }
        if (s_gain_set) {
            lopts.rtlsdr_gain_db = s_gain_db;
        } else if (args.usb.rf_gain_set && fabs(args.usb.rf_gain - 40.0) > 1e-6) {
            /* Guard against gnss_cli.c's 40.0 dB RTL-SDR profile default so our
             * E1 bench-qualified 49.6 dB default wins unless explicitly overridden. */
            lopts.rtlsdr_gain_db = args.usb.rf_gain;
        }
        if (s_no_bias_tee) {
            lopts.bias_tee_enable = false;
        } else if (args.bias_tee || args.usb.bias_tee) {
            lopts.bias_tee_enable = true;
        }
        if (s_max_dopp_set && s_max_dopp_hz > 0.0) lopts.acq_doppler_max_hz = s_max_dopp_hz;
        if (s_acq_ms_set && s_acq_ms >= 8) {
            int p = (s_acq_ms / 4) - 1;
            if (p < 1) p = 1;
            lopts.acq_periods = p;
        }
        if (s_ppm_set) lopts.ppm_correction = s_ppm;
        if (args.num_sec_set && args.num_sec > 0.0) lopts.duration_s = args.num_sec;
        if (args.prns_set) {
            lopts.n_prns = args.num_prns;
            for (int i = 0; i < args.num_prns && i < 64; i++) lopts.prns[i] = args.prns[i];
        }
        if (args.alt_set) {
            lopts.enable_alt = true;
            lopts.target_alt = args.alt;
        }
        if (args.alt_constraint) {
            lopts.enable_alt = true;
        }
        if (s_filter_bw_hz > 0.0) {
            lopts.filter_bw_hz = (uint32_t)llround(s_filter_bw_hz);
        }
        if (args.raim_set) lopts.enable_raim = args.raim_enabled;
        if (args.tropo_set) lopts.enable_tropo = args.tropo_enabled;
        if (args.iono_set) lopts.enable_iono = args.iono_enabled;
        if (args.hatch_set) lopts.enable_hatch = args.hatch_enabled;
        if (args.truth_set && args.truth[0] != '\0') {
            double tlat = 0, tlon = 0, talt = 0;
            if (gnss_cli_parse_lla(args.truth, &tlat, &tlon, &talt) == 0) {
                lopts.has_truth = true;
                lopts.truth_lat_deg = tlat;
                lopts.truth_lon_deg = tlon;
                lopts.truth_alt_m = talt;
            }
        }
        if (args.max_pos_error_set && args.max_pos_error > 0.0) {
            lopts.max_pos_error_m = args.max_pos_error;
        }
        if (args.json_set && args.json[0] != '\0') lopts.json_out_path = args.json;
        if (s_s3_jsonl_path && s_s3_jsonl_path[0] != '\0') lopts.s3_jsonl_out_path = s_s3_jsonl_path;
        lopts.invert_spectrum = s_invert_spectrum;
        lopts.verbose = args.verbose;

        if (lopts.verbose) logger_set_level(GNSS_LOG_LEVEL_INFO);
        else               logger_set_quiet(true);

        e1b_live_summary_t summary;
        int lrc = e1b_live_run(&lopts, &summary);
        return (lrc == 0) ? 0 : 1;
    }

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
        cfg.alt_constraint = true;
        cfg.target_alt = args.alt;
    }
    if (args.alt_constraint) {
        cfg.alt_constraint = true;
    }
    if (s_s3_jsonl_path && s_s3_jsonl_path[0] != '\0') {
        cfg.s3_jsonl_path = s_s3_jsonl_path;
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
    if (args.raim_set) {
        cfg.raim_set = true;
        cfg.raim_enabled = args.raim_enabled;
    }
    if (args.tropo_set) {
        cfg.tropo_set = true;
        cfg.tropo_enabled = args.tropo_enabled;
    }
    if (args.iono_set) {
        cfg.iono_set = true;
        cfg.iono_enabled = args.iono_enabled;
    }
    if (args.hatch_set) {
        cfg.hatch_set = true;
        cfg.hatch_enabled = args.hatch_enabled;
    }
    if (s_modulation_set)
        cfg.modulation = s_modulation;
    else if (args.sigmf_loaded && args.sigmf_path[0])
        cfg.modulation = sigmf_modulation(args.sigmf_path);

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

    bool s3_ok = rx.s3_receipt_complete;
    e1b_receiver_free(&rx);
    return s3_ok ? 0 : 1;
}
