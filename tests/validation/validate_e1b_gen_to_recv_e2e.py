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
    p.add_argument("--max-pos-error", type=float, default=None,
                   help="truth gate in meters (default: 15 m for >=35 s, 45 m shorter)")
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
    return tracked, valid_eph, words, fixes, failures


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
    if args.max_pos_error is None:
        args.max_pos_error = 15.0 if args.duration >= 35 else 45.0
    for path in (args.gen, args.recv, args.rinex):
        if not Path(path).is_file():
            print(f"FAIL: missing required file: {path}", file=sys.stderr)
            return 2

    work = Path(tempfile.mkdtemp(prefix="e1b_gen_recv_", dir=args.tmp_root))
    capture = work / "e1b_tokyo.bin"
    result = work / "result.json"
    zero_result = work / "zero_result.json"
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
            "-t", "2022/02/19,22:00:00",
            "--cboc" if args.cboc else "--boc11",
            "-b", "16",
            "-E", "5",
        ]
        if args.cboc:
            gen_cmd.append("--force-cboc")
        print("generator:", " ".join(gen_cmd))
        run(gen_cmd, work / "gen.log", timeout=max(120, args.duration * 4))

        meta = Path(str(capture) + ".sigmf-meta")
        if not meta.is_file():
            raise RuntimeError(f"missing companion metadata: {meta}")

        recv_cmd = [
            args.recv,
            "-f", str(capture),
            "-F", "2xi16",
            "--fs", fs_arg,
            "-m", f"{args.lat},{args.lon},{args.alt}",
            "--max-pos-error", str(args.max_pos_error),
            "-o", str(result),
        ]
        print("receiver:", " ".join(recv_cmd))
        run(recv_cmd, work / "recv.log", timeout=max(300, args.duration * 10))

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
        zero_cmd = [args.recv, "-f", str(capture), "-o", str(zero_result)]
        print("receiver (zero-flag):", " ".join(zero_cmd))
        run(zero_cmd, work / "recv_zero.log", timeout=max(300, args.duration * 10))
        with open(zero_result, encoding="utf-8") as f:
            zero_data = json.load(f)
        z_tracked, z_eph, z_words, z_fixes, z_failures = check_navigation(zero_data)
        print(f"zero-flag tracked: {z_tracked}, ephemerides: {z_eph}, "
              f"words: {z_words}, fixes: {len(z_fixes)}")
        failures.extend(f"zero-flag: {f}" for f in z_failures)
        for truth_key in ("truth_3d_error_m", "truth_gate_pass"):
            if truth_key in zero_data:
                failures.append(f"zero-flag result leaked {truth_key}")

        # Atmospheric override pass must visibly change the solution; identical
        # output means the --no-tropo/--no-iono flags never reached the solver.
        override_cmd = recv_cmd[:-2] + ["-o", str(override_result),
                                        "--no-tropo", "--no-iono"]
        print("receiver (no-atmos):", " ".join(override_cmd))
        run(override_cmd, work / "recv_override.log",
            timeout=max(300, args.duration * 10))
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
