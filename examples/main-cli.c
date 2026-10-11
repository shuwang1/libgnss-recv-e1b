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

static double parse_hz(const char *s)
{
    char *end = NULL;
    double v = strtod(s, &end);
    if (end && (*end == 'k' || *end == 'K')) v *= 1e3;
    else if (end && (*end == 'm' || *end == 'M')) v *= 1e6;
    else if (end && (*end == 'g' || *end == 'G')) v *= 1e9;
    return v;
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "usage: %s -f <file> -t <fmt> [options]\n"
        "  -f <file>       IQ recording path\n"
        "  -t <fmt>        2xf32|2xi16|2xi16-be|2xi8|rtlsdr-file|i8|4bit|2bit|1bit\n"
        "  --fs <hz>       sample rate (K/M/G suffix ok; default 4.092M)\n"
        "  --fi <hz>       intermediate frequency (default 0)\n"
        "  --sats a,b,c    restrict to these Galileo PRNs (default 1..36)\n"
        "  --skip-sec <s>  start this far into the file\n"
        "  --num-sec <s>   process at most this many seconds\n"
        "  --invert        recording spectrum is inverted (high-side LO)\n"
        "  -x              exit once every requested PRN has a valid ephemeris\n"
        "  --json <path>   write JSON summary (- = stdout)\n"
        "  --download-almanac download latest GSC Galileo XML almanac\n"
        "  --almanac <path> load local Galileo XML almanac\n"
        "  --alt <meters>  enforce altitude constraint in meters (default 100.0)\n"
        "  -v              verbose per-SV LOCK/LOST/TRCK logging to stderr\n",
        prog);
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

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-f") && i + 1 < argc) cfg.path = argv[++i];
        else if (!strcmp(a, "-t") && i + 1 < argc) {
            cfg.fmt = e1b_iq_format_from_str(argv[++i]);
            have_fmt = true;
        }
        else if (!strcmp(a, "--fs") && i + 1 < argc) cfg.fs = parse_hz(argv[++i]);
        else if (!strcmp(a, "--fi") && i + 1 < argc) cfg.fi = parse_hz(argv[++i]);
        else if (!strcmp(a, "--skip-sec") && i + 1 < argc) cfg.skip_sec = atof(argv[++i]);
        else if (!strcmp(a, "--num-sec") && i + 1 < argc) cfg.max_sec = atof(argv[++i]);
        else if (!strcmp(a, "--invert")) cfg.invert_spectrum = true;
        else if (!strcmp(a, "-x")) cfg.exit_on_eph = true;
        else if (!strcmp(a, "-v")) cfg.verbose = true;
        else if (!strcmp(a, "--json") && i + 1 < argc) json_path = argv[++i];
        else if (!strcmp(a, "--download-almanac")) cfg.download_almanac = true;
        else if (!strcmp(a, "--almanac") && i + 1 < argc) cfg.almanac_path = argv[++i];
        else if (!strcmp(a, "--alt") && i + 1 < argc) {
            cfg.enable_alt = true;
            cfg.target_alt = atof(argv[++i]);
        }
        else if (!strcmp(a, "--sats") && i + 1 < argc) {
            cfg.n_prns = 0;
            char *tok = strtok(argv[++i], ",");
            while (tok && cfg.n_prns < 64) {
                int prn = atoi(tok);
                if (prn >= 1 && prn <= 50) cfg.prns[cfg.n_prns++] = prn;
                tok = strtok(NULL, ",");
            }
        }
        else { fprintf(stderr, "unknown/incomplete arg: %s\n", a); usage(argv[0]); return 2; }
    }

    if (cfg.download_almanac && !cfg.path) {
        galileo_almanac_t alm;
        int rc = galileo_almanac_download_and_load(NULL, &alm);
        if (rc == 0) {
            fprintf(stdout, "Successfully downloaded Galileo almanac: %d satellites from '%s'\n",
                    alm.num_sats, alm.file_path);
            return 0;
        } else {
            fprintf(stderr, "Failed to download Galileo almanac (status %d)\n", rc);
            return 1;
        }
    }

    if (!cfg.path || !have_fmt) { usage(argv[0]); return 2; }
    if (cfg.fmt == E1B_IQ_UNKNOWN) { fprintf(stderr, "unknown -t format\n"); return 2; }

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

    e1b_receiver_run(&rx);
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
