#!/usr/bin/env python3
"""End-to-end CLI validation: libgnss-gen-e1b -> libgnss-recv-e1b.

Generates a static Galileo E1-B scenario (BOC(1,1) or CBOC(6,1,1/11)) with the
promoted generator CLI, decodes it with the receiver CLI, and checks acquisition,
tracking, I/NAV ephemerides, PVT fixes, and the truth gate. Each capture is also
run through the zero-flag SigMF discovery path (truth keys must stay absent) and
the explicit `--no-tropo --no-iono` override path (solution must be distinct).

This is a validation harness (about 2 minutes and ~650 MB per 40 s capture at
4.092 MS/s), not a CTest entry; pass --keep to inspect the capture.
"""

import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def parse_args():
    repo = Path(__file__).resolve().parents[2]
    gnss_root = repo.parent
    default_gen = os.environ.get(
        "GEN_CLI", str(gnss_root / "libgnss-gen-e1b/build/galileo-sdr-sim"))
    default_recv = os.environ.get(
        "RECV_CLI", str(repo / "build/libgnss-recv-e1b-cli"))
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--gen", default=default_gen)
    p.add_argument("--generator-kind", choices=["auto", "gen-l1", "gen-e1b"],
                   default="auto",
                   help="Generator CLI flavor; auto infers gen-l1-signals as gen-l1")
    p.add_argument("--recv", default=default_recv)
    p.add_argument("--rinex", default=str(
        gnss_root / "libgnss-gen-e1b/data/rinex_files/20feb2022.rnx"))
    p.add_argument("--duration", type=int, default=40)
    p.add_argument("--fs", type=int, default=None,
                   help="sample rate (default: 8192000 with --cboc, else 4092000)")
    p.add_argument("--cboc", action="store_true",
                   help="generate CBOC(6,1,1/11) (forces CBOC at 8.192 MS/s)")
    p.add_argument("--lat", type=float, default=35.6674)
    p.add_argument("--lon", type=float, default=139.7917)
    p.add_argument("--alt", type=float, default=100.0)
    p.add_argument("--start-time", default="2022/02/19,22:00:05",
                   help="Scenario start. Default 22:00:05 (not :00) matches the "
                        "generator-side qualification convention: a :00 start puts "
                        "the transmit-aligned I/NAV page epoch just before the first "
                        "30 s subframe boundary, so PRN 30's ephemeris age gate "
                        "(10800 s) defers its allocation until the t=30 s link "
                        "refresh. The resulting 6-SV/PDOP~9.4 geometry does not meet "
                        "the 1.0 m truth gate with BOC(1,1); CBOC and non-:00 starts "
                        "pass.")
    p.add_argument("--cn0", type=float, default=45.0,
                   help="gen-l1-signals calibrated C/N0 in dB-Hz (passed as -n)")
    p.add_argument("--max-pos-error", type=float, default=None,
                   help="truth gate in meters (default: 1.0 m for >=40 s, 45 m shorter)")
    p.add_argument("--mode", choices=["post-proc", "realtime"], default=None,
                   help="receiver file mode (-M); default leaves the CLI default")
    p.add_argument("--tmp-root", default=None)
    p.add_argument("--keep", action="store_true")
    return p.parse_args()


def run(cmd, log_path, timeout):
    with open(log_path, "w", encoding="utf-8") as log:
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, timeout=timeout)
        log.write(proc.stdout)
    if proc.returncode != 0:
        tail = "\n".join(proc.stdout.splitlines()[-30:])
        raise RuntimeError(
            f"command failed ({proc.returncode}): {' '.join(cmd)}\n{tail}")
    return proc.stdout


def summarize(data):
    sats = data.get("sats", [])
    tracked = [s["prn"] for s in sats if s.get("tracking")]
    valid_eph = [s["prn"] for s in sats if s.get("ephemeris", {}).get("valid")]
    words = sum(int(s.get("words_ok", 0)) for s in sats)
    fixes = data.get("fixes", [])
    return tracked, valid_eph, words, fixes


def check_navigation(data, min_words=10):
    tracked, valid_eph, words, fixes = summarize(data)
    failures = []
    if len(tracked) < 4:
        failures.append(f"tracked {len(tracked)} < 4")
    if len(valid_eph) < 4:
        failures.append(f"valid ephemerides {len(valid_eph)} < 4")
    if words < min_words:
        failures.append(f"CRC-valid words {words} < {min_words}")
    if len(fixes) < 5:
        failures.append(f"PVT fixes {len(fixes)} < 5")
    crc_after_ok = 0
    for s in data.get("sats", []):
        nh = s.get("nav_health") or {}
        crc_after_ok += int(nh.get("crc_fail_after_ok", 0))
    if crc_after_ok != 0:
        failures.append(f"CRC failures after first valid word {crc_after_ok} != 0")
    return tracked, valid_eph, words, fixes, failures


def check_s3_provenance(path, expected_run_id=None, expected_aiding=0):
    failures = []
    records = []
    if not Path(path).is_file():
        return 0, [f"S3 JSONL missing: {path}"]
    with open(path, encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line)
            except json.JSONDecodeError as exc:
                failures.append(f"S3 line {lineno} invalid JSON: {exc}")
                continue
            if "aiding_flags" in obj:
                records.append(obj)
    if len(records) < 5:
        failures.append(f"S3 fix records {len(records)} < 5")
    for i, rec in enumerate(records):
        tag = f"S3 fix[{i}]"
        if rec.get("aiding_flags") != expected_aiding:
            failures.append(f"{tag} aiding_flags {rec.get('aiding_flags')} != {expected_aiding}")
        if rec.get("ever_aided") is not False:
            failures.append(f"{tag} ever_aided {rec.get('ever_aided')} != false")
        if rec.get("autonomous_eligible") is not True:
            failures.append(f"{tag} autonomous_eligible {rec.get('autonomous_eligible')} != true")
        if rec.get("input_mode") != "file_replay":
            failures.append(f"{tag} input_mode {rec.get('input_mode')} != file_replay")
        if rec.get("nav_source") != "same_session_rf":
            failures.append(f"{tag} nav_source {rec.get('nav_source')} != same_session_rf")
        if expected_run_id and rec.get("run_id") != expected_run_id:
            failures.append(f"{tag} run_id {rec.get('run_id')} != {expected_run_id}")
    return len(records), failures


def mean_recent_shift_m(fixes_a, fixes_b, tail=3):
    common = min(len(fixes_a), len(fixes_b), tail)
    if common <= 0:
        return 0.0
    total = 0.0
    for i in range(1, common + 1):
        ea = fixes_a[-i].get("ecef", [0.0, 0.0, 0.0])
        eb = fixes_b[-i].get("ecef", [0.0, 0.0, 0.0])
        total += math.sqrt(sum((a - b) ** 2 for a, b in zip(ea, eb)))
    return total / common


def main():
    args = parse_args()
    if args.fs is None:
        args.fs = 8192000 if args.cboc else 4092000
    generator_kind = args.generator_kind
    if generator_kind == "auto":
        generator_kind = "gen-l1" if Path(args.gen).name == "gen-l1-signals" else "gen-e1b"
    if args.tmp_root is None:
        repo_build = Path(__file__).resolve().parents[2] / "build"
        if repo_build.is_dir():
            args.tmp_root = str(repo_build)
    if args.max_pos_error is None:
        args.max_pos_error = 1.0 if args.duration >= 40 else 45.0
    for path in (args.gen, args.recv, args.rinex):
        if not Path(path).is_file():
            print(f"FAIL: missing required file: {path}", file=sys.stderr)
            return 2

    work = Path(tempfile.mkdtemp(prefix="e1b_gen_recv_", dir=args.tmp_root))
    capture = work / "e1b_tokyo.bin"
    result = work / "result.json"
    zero_result = work / "zero_result.json"
    zero_s3 = work / "zero_s3.jsonl"
    override_result = work / "override_result.json"
    try:
        fs_arg = f"{args.fs / 1e6:.3f}M"
        gen_cmd = [
            args.gen,
            "-e", args.rinex,
            "-o", str(capture),
            "-d", str(args.duration),
            "-s", str(args.fs),
            "-l", f"{args.lat},{args.lon},{args.alt}",
            "-t", args.start_time,
            "--cboc" if args.cboc else "--boc11",
            "-b", "16",
            "-E", "5",
        ]
        if generator_kind == "gen-l1":
            gen_cmd += ["--e1b", "--format", "ci16",
                        "--cn0-ref", "composite",
                        "-n", f"{args.cn0:g}"]
        if args.cboc:
            gen_cmd.append("--force-cboc")
        print("generator:", " ".join(gen_cmd))
        run(gen_cmd, work / "gen.log", timeout=max(120, args.duration * 4))

        meta = Path(str(capture) + ".sigmf-meta")
        if not meta.is_file():
            raise RuntimeError(f"missing companion metadata: {meta}")

        mode_args = ["-M", args.mode] if args.mode else []
        recv_cmd = [
            args.recv,
            "-f", str(capture),
            "-F", "2xi16",
            "--fs", fs_arg,
            "-m", f"{args.lat},{args.lon},{args.alt}",
            "--max-pos-error", str(args.max_pos_error),
            "-o", str(result),
        ] + mode_args
        print("receiver:", " ".join(recv_cmd))
        run(recv_cmd, work / "recv.log", timeout=max(900, args.duration * 10))

        with open(result, encoding="utf-8") as f:
            data = json.load(f)

        tracked, valid_eph, words, fixes, failures = check_navigation(data)
        error_m = data.get("truth_3d_error_m")
        gate = data.get("truth_gate_pass")

        print(f"tracked PRNs: {tracked}")
        print(f"valid ephemerides: {valid_eph}")
        print(f"CRC-valid words: {words}, fixes: {len(fixes)}")
        print(f"truth_3d_error_m: {error_m}, truth_gate_pass: {gate}")

        if gate is not True:
            failures.append(f"truth_gate_pass is {gate}")
        if error_m is None or error_m > args.max_pos_error:
            failures.append(f"truth error {error_m} > {args.max_pos_error} m")

        # Zero-flag SigMF discovery pass: no explicit format/rate/truth, and
        # SH-INT-01 keeps companion simulation truth out of the receiver result.
        zero_cmd = [args.recv, "-f", str(capture), "-o", str(zero_result),
                    "--s3-jsonl", str(zero_s3)]
        print("receiver (zero-flag):", " ".join(zero_cmd))
        run(zero_cmd, work / "recv_zero.log", timeout=max(900, args.duration * 10))
        with open(zero_result, encoding="utf-8") as f:
            zero_data = json.load(f)
        z_tracked, z_eph, z_words, z_fixes, z_failures = check_navigation(zero_data)
        print(f"zero-flag tracked: {z_tracked}, ephemerides: {z_eph}, "
              f"words: {z_words}, fixes: {len(z_fixes)}")
        failures.extend(f"zero-flag: {f}" for f in z_failures)
        for truth_key in ("truth_3d_error_m", "truth_gate_pass"):
            if truth_key in zero_data:
                failures.append(f"zero-flag result leaked {truth_key}")
        s3_count, s3_failures = check_s3_provenance(
            zero_s3, expected_run_id="e1b-file-replay")
        print(f"zero-flag S3 provenance records: {s3_count}, "
              f"failures: {len(s3_failures)}")
        failures.extend(s3_failures)

        # Atmospheric override pass must visibly change the solution; identical
        # output means the --no-tropo/--no-iono flags never reached the solver.
        override_base = [
            args.recv,
            "-f", str(capture),
            "-F", "2xi16",
            "--fs", fs_arg,
            "-m", f"{args.lat},{args.lon},{args.alt}",
            "--max-pos-error", str(args.max_pos_error),
        ] + mode_args
        override_cmd = override_base + ["-o", str(override_result),
                                        "--no-tropo", "--no-iono"]
        print("receiver (no-atmos):", " ".join(override_cmd))
        run(override_cmd, work / "recv_override.log",
            timeout=max(900, args.duration * 10))
        with open(override_result, encoding="utf-8") as f:
            override_data = json.load(f)
        o_tracked, o_eph, o_words, o_fixes, o_failures = check_navigation(
            override_data, min_words=0)
        o_error = override_data.get("truth_3d_error_m")
        shift_m = mean_recent_shift_m(fixes, o_fixes)
        err_delta = (abs(o_error - error_m)
                     if o_error is not None and error_m is not None else 0.0)
        print(f"no-atmos tracked: {o_tracked}, ephemerides: {o_eph}, "
              f"fixes: {len(o_fixes)}, truth_3d_error_m: {o_error}, "
              f"mean position shift: {shift_m:.3f} m")
        if "truth_3d_error_m" not in override_data or "truth_gate_pass" not in override_data:
            failures.append("no-atmos explicit run lost truth keys")
        if not o_fixes:
            failures.append("no-atmos run produced no fixes")
        if shift_m < 0.25 and err_delta < 0.25:
            failures.append(
                f"no-atmos result not distinct (shift {shift_m:.3f} m, "
                f"error delta {err_delta:.3f} m)")

        if failures:
            print("FAIL: " + "; ".join(failures), file=sys.stderr)
            print(f"logs kept in {work}", file=sys.stderr)
            args.keep = True
            return 1
        print("PASS: generator -> receiver E1-B CLI validation")
        return 0
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        print(f"logs kept in {work}", file=sys.stderr)
        args.keep = True
        return 1
    finally:
        if not args.keep:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
