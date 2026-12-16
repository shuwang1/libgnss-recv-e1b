#!/usr/bin/env python3
"""End-to-end CLI validation: libgnss-gen-e1b -> libgnss-recv-e1b.

Generates a short static Galileo E1-B BOC(1,1) scenario with the promoted
generator CLI, decodes it with the receiver CLI, and checks acquisition,
tracking, I/NAV ephemerides, PVT fixes, and the truth gate.

This is a validation harness (about 2 minutes and ~650 MB per 40 s capture at
4.092 MS/s), not a CTest entry; pass --keep to inspect the capture.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def parse_args():
    repo = Path(__file__).resolve().parents[2]
    gnss_root = repo.parent
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--gen", default=str(gnss_root / "libgnss-gen-e1b/build/galileo-sdr-sim"))
    p.add_argument("--recv", default=str(repo / "build/libgnss-recv-e1b-cli"))
    p.add_argument("--rinex", default=str(
        gnss_root / "libgnss-gen-e1b/data/rinex_files/20feb2022.rnx"))
    p.add_argument("--duration", type=int, default=40)
    p.add_argument("--fs", type=int, default=4092000)
    p.add_argument("--lat", type=float, default=35.6674)
    p.add_argument("--lon", type=float, default=139.7917)
    p.add_argument("--alt", type=float, default=100.0)
    p.add_argument("--max-pos-error", type=float, default=100.0)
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


def main():
    args = parse_args()
    for path in (args.gen, args.recv, args.rinex):
        if not Path(path).is_file():
            print(f"FAIL: missing required file: {path}", file=sys.stderr)
            return 2

    work = Path(tempfile.mkdtemp(prefix="e1b_gen_recv_", dir=args.tmp_root))
    capture = work / "e1b_tokyo.bin"
    result = work / "result.json"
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
            "--boc11",
            "-b", "16",
            "-E", "5",
        ]
        print("generator:", " ".join(gen_cmd))
        run(gen_cmd, work / "gen.log", timeout=max(120, args.duration * 4))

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

        sats = data.get("sats", [])
        tracked = [s["prn"] for s in sats if s.get("tracking")]
        valid_eph = [s["prn"] for s in sats
                     if s.get("ephemeris", {}).get("valid")]
        words = sum(int(s.get("words_ok", 0)) for s in sats)
        fixes = data.get("fixes", [])
        error_m = data.get("truth_3d_error_m")
        gate = data.get("truth_gate_pass")

        print(f"tracked PRNs: {tracked}")
        print(f"valid ephemerides: {valid_eph}")
        print(f"CRC-valid words: {words}, fixes: {len(fixes)}")
        print(f"truth_3d_error_m: {error_m}, truth_gate_pass: {gate}")

        failures = []
        if len(tracked) < 4:
            failures.append(f"tracked {len(tracked)} < 4")
        if len(valid_eph) < 4:
            failures.append(f"valid ephemerides {len(valid_eph)} < 4")
        if words < 10:
            failures.append(f"CRC-valid words {words} < 10")
        if len(fixes) < 5:
            failures.append(f"PVT fixes {len(fixes)} < 5")
        if gate is not True:
            failures.append(f"truth_gate_pass is {gate}")
        if error_m is None or error_m > args.max_pos_error:
            failures.append(f"truth error {error_m} > {args.max_pos_error} m")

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
