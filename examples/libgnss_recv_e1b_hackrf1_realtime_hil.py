#!/usr/bin/env python3
"""
Rev 2.2 Bound HIL Runner — libgnss-recv-e1b (Galileo E1-B)
Delegates all telemetry parsing, provenance, SHA-256 binding, and gate scoring
to shared canonical /home/shu/Documents/gnss-implementations/tests/libgnss_hil_scorer.py.
"""

import argparse
import csv
import datetime
import json
import os
import subprocess
import sys
import time

SCORER_DIR = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tests")
if SCORER_DIR not in sys.path:
    sys.path.insert(0, SCORER_DIR)

import libgnss_hil_scorer as scorer

try:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    HAS_MPL = True
except Exception:
    HAS_MPL = False

REPO_DIR_NAME = "libgnss-recv-e1b"
REPO_NAME = "libgnss_recv_e1b"
SIGNAL_NAME = "Galileo E1-B"
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN_PATH = os.path.join(REPO_ROOT, "build/libgnss-recv-e1b-cli")

DEFAULT_FC_HZ = 1575420000.0
DEFAULT_FS_HZ = 8192000.0
DEFAULT_DATATYPE = "ci8"
DEFAULT_DURATION_S = 60.0
DEFAULT_MAX_POS_ERROR_M = 1000.0
DEFAULT_SNAPSHOT = "/tmp/live_carmel_valley_1575m42_8p192m.sigmf-data"
SUPPORTS_NATIVE_HACKRF = True
SUPPORTED_LIVE_HW = ["hackrf_8p192msps_ci8", "rtlsdr_2p56msps_cu8"]
EXTRA_ARGS = []

# Re-export canonical scorer entry points for direct unit testing
SITE_RECORD = scorer.SITE_RECORD
parse_telemetry = scorer.parse_telemetry
evaluate_gates = scorer.evaluate_gates


def run_cmd(cmd, timeout=180):
    t0 = time.monotonic()
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=timeout)
    return p.returncode, p.stdout, p.stderr, time.monotonic() - t0


def check_hackrf_device(serial=None):
    try:
        rc, out, err, _ = run_cmd(["hackrf_info"], timeout=10)
    except Exception as exc:
        return False, f"hackrf_info failed: {exc}"
    if rc != 0 or "Found HackRF" not in (out + err):
        return False, f"HackRF not detected (rc={rc}): {(out + err).strip()}"
    if serial and serial != "default" and serial not in out:
        return False, f"Requested HackRF serial {serial} not found"
    return True, out.strip()


def build_receiver_cmd(input_mode, snapshot_path, fs_hz, duration_s, native_json_path,
                       almanac_file=None, captured_at_unix=None, bias_tee=True, serial=None,
                       fc_hz=None, s3_jsonl_path=None, filter_bw_hz=None):
    """
    Build receiver CLI command for strictly COLD UNAIDED AUTONOMOUS operation.
    CRITICAL P0 RULE: NEVER pass --lat, --lon, --alt, --alt-constraint, -m (truth),
    external RINEX, or almanac (unless explicitly supplied by caller for diagnostics).
    """
    _ = (captured_at_unix, fc_hz)
    cmd = [BIN_PATH]
    if input_mode == "native_usb":
        cmd.extend(["-M", "realtime", "-R", "hackrf"])
        if bias_tee:
            cmd.append("--bias-tee")
        cmd.extend(["-U", serial if (serial and serial != "default") else "0"])
        if filter_bw_hz is not None:
            cmd.extend(["--filter-bw", str(int(filter_bw_hz))])
    else:
        cmd.extend(["-M", "post-proc", "-f", snapshot_path])

    cmd.extend(["--fs", str(int(fs_hz)), "-F", DEFAULT_DATATYPE, "--num-sec", str(int(duration_s)), "-o", native_json_path])
    if s3_jsonl_path:
        cmd.extend(["--s3-jsonl", s3_jsonl_path])
    if almanac_file and os.path.isfile(almanac_file):
        cmd.extend(["--almanac", almanac_file])
    if EXTRA_ARGS:
        cmd.extend(EXTRA_ARGS)
    return cmd


def find_sidecar(iq_path):
    if not iq_path:
        return None
    stem = os.path.splitext(iq_path)[0]
    for cand in (stem + ".sigmf-meta", iq_path + ".sigmf-meta"):
        if os.path.isfile(cand):
            return cand
    return None


def save_outputs(parsed, gates, cfg, plot_paths, csv_path, md_path, json_path, elapsed_s, cmd_used, prov=None):
    if prov is None:
        prov = scorer.get_repo_provenance(REPO_ROOT)
    svs = sorted(parsed["cn0"].keys())
    if HAS_MPL:
        fig, axes = plt.subplots(2, 2, figsize=(14, 9))
        fig.suptitle(f"{REPO_DIR_NAME} — HackRF One 8.192 MS/s ({cfg['input_mode']})", fontsize=13, fontweight="bold")
        ax1, ax2, ax3, ax4 = axes[0, 0], axes[0, 1], axes[1, 0], axes[1, 1]
        if svs:
            means = [sum(parsed["cn0"][sv]) / len(parsed["cn0"][sv]) for sv in svs]
            ax1.bar(svs, means, color="#2980b9")
            ax1.axhline(28.0, color="red", linestyle="--", linewidth=1, label="Lock floor (28 dB-Hz)")
            ax1.legend(fontsize=8)
        ax1.set_title("Tracked Satellites Mean C/N0 (dB-Hz)")
        ax1.set_ylabel("C/N0 (dB-Hz)")
        enu = gates["enu_series"]
        if enu:
            ax2.scatter([p[1] for p in enu], [p[2] for p in enu], s=12, alpha=0.7)
            ax2.scatter([0], [0], color="red", marker="x", s=80, label="Declared ARP")
            ax2.set_title("Horizontal Scatter vs Declared ARP (m)")
            ax2.set_xlabel("East (m)")
            ax2.set_ylabel("North (m)")
            ax2.legend(fontsize=8)
            ax3.plot([p[0] for p in enu], [p[4] for p in enu], label="2D Error (m)")
            ax3.plot([p[0] for p in enu], [p[5] for p in enu], label="3D Error (m)")
            ax3.set_title("2D & 3D Position Error Time Series")
            ax3.legend(fontsize=8)
        else:
            ax2.text(0.5, 0.5, "No Eligible 3D Fixes", ha="center", va="center", transform=ax2.transAxes)
            ax3.text(0.5, 0.5, "No Eligible 3D Fixes", ha="center", va="center", transform=ax3.transAxes)
        summary_txt = (
            f"Site Record: {gates['site_record_id']}\n"
            f"Input Mode: {gates['input_mode']} (rc={gates['receiver_returncode']})\n"
            f"Transport: {gates['transport_status']} (drops={parsed['usb_drops']})\n"
            f"Frame Sync: {gates['num_frame_sync_svs']} | Nav Eph: {gates['num_nav_ephem_svs']}\n"
            f"Auto 2D RMS/Med/P95: {gates['err_2d_autonomous']['rms_m']} / {gates['err_2d_autonomous']['median_m']} / {gates['err_2d_autonomous']['p95_m']} m\n"
            f"Auto 3D RMS/Med/P95: {gates['err_3d_autonomous']['rms_m']} / {gates['err_3d_autonomous']['median_m']} / {gates['err_3d_autonomous']['p95_m']} m\n"
            f"1 Hz 3D RMS: {gates['err_3d_1hz']['rms_m']} m (N={gates['err_3d_1hz']['count']}) | TTFF: {gates['ttff_s']} s\n"
            f"Overall Gate: {'PASS' if gates['overall_pass'] else 'FAIL'}"
        )
        ax4.axis("off")
        ax4.text(0.05, 0.5, summary_txt, va="center", family="monospace", fontsize=9)
        plt.tight_layout()
        for pp in plot_paths:
            os.makedirs(os.path.dirname(os.path.abspath(pp)), exist_ok=True)
            plt.savefig(pp, dpi=140)
        plt.close()

    os.makedirs(os.path.dirname(os.path.abspath(csv_path)), exist_ok=True)
    with open(csv_path, "w", newline="", encoding="utf-8") as fp:
        w = csv.writer(fp)
        w.writerow(["sv", "mean_cn0_dbhz", "mean_doppler_hz", "frame_sync", "nav_ephem"])
        for sv in svs:
            dvals = parsed["doppler"].get(sv, [])
            w.writerow([
                sv,
                f"{sum(parsed['cn0'][sv]) / len(parsed['cn0'][sv]):.2f}",
                f"{(sum(dvals) / len(dvals)):.2f}" if dvals else "",
                "YES" if sv in parsed["frame_sync_svs"] else "NO",
                "YES" if sv in parsed["nav_ephem_svs"] else "NO",
            ])

    now_iso = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    snap_path = cfg.get("snapshot_path")
    sidecar_path = find_sidecar(snap_path)
    receipt = {
        "schema_version": "2.2",
        "repo": REPO_DIR_NAME,
        "supported_live_hw": SUPPORTED_LIVE_HW,
        "git_commit": prov["git_commit"],
        "git_dirty": prov["git_dirty"],
        "submodules": prov["submodules"],
        "executable_path": BIN_PATH,
        "executable_sha256": scorer.sha256_file(BIN_PATH),
        "hil_runner_sha256": scorer.sha256_file(os.path.abspath(__file__)),
        "scorer_sha256": scorer.sha256_file(os.path.abspath(scorer.__file__)),
        "snapshot_path": snap_path,
        "snapshot_iq_sha256": scorer.sha256_file(snap_path) if snap_path else None,
        "sidecar_path": sidecar_path,
        "sidecar_sha256": scorer.sha256_file(sidecar_path) if sidecar_path else None,
        "timestamp_utc": now_iso,
        "signal": SIGNAL_NAME,
        "site_record": SITE_RECORD,
        "input_mode": cfg["input_mode"],
        "command": cmd_used,
        "sample_rate_hz": cfg["fs_hz"],
        "center_freq_hz": cfg["fc_hz"],
        "datatype": DEFAULT_DATATYPE,
        "duration_s": cfg["duration_s"],
        "elapsed_s": round(elapsed_s, 2),
        "receiver_returncode": gates["receiver_returncode"],
        "receipt_complete": gates["receipt_complete"],
        "transport_status": gates["transport_status"],
        "transport_pass": gates["transport_pass"],
        "usb_drops": parsed["usb_drops"],
        "pairs_received": parsed["pairs_received"],
        "pairs_processed": parsed["pairs_processed"],
        "tracked_svs": svs,
        "mean_cn0_dbhz": gates["mean_cn0_dbhz"],
        "frame_sync_svs": parsed["frame_sync_svs"],
        "nav_ephem_svs": parsed["nav_ephem_svs"],
        "decoded_subframes": parsed["decoded_subframes"],
        "parity_fail": parsed["parity_fail"],
        "fixes_total": gates["fixes_total"],
        "fixes_autonomous_eligible": gates["fixes_autonomous_eligible"],
        "fixes_missing_alt": gates["fixes_missing_alt"],
        "ttff_s": gates["ttff_s"],
        "err_2d_all": gates["err_2d_all"],
        "err_3d_all": gates["err_3d_all"],
        "err_vert_abs_all": gates["err_vert_abs_all"],
        "err_2d_autonomous": gates["err_2d_autonomous"],
        "err_3d_autonomous": gates["err_3d_autonomous"],
        "err_2d_1hz": gates["err_2d_1hz"],
        "err_3d_1hz": gates["err_3d_1hz"],
        "gate1_frame_sync_pass": gates["gate1_frame_sync_pass"],
        "gate2_nav_decode_pass": gates["gate2_nav_decode_pass"],
        "gate3_pos_accuracy_pass": gates["gate3_pos_accuracy_pass"],
        "overall_pass": gates["overall_pass"],
    }
    os.makedirs(os.path.dirname(os.path.abspath(json_path)), exist_ok=True)
    with open(json_path, "w", encoding="utf-8") as fp:
        json.dump(receipt, fp, indent=2)

    os.makedirs(os.path.dirname(os.path.abspath(md_path)), exist_ok=True)
    with open(md_path, "w", encoding="utf-8") as fp:
        fp.write(f"# HackRF One 8.192 MS/s Bound HIL Report (Rev 2.2) — `{REPO_DIR_NAME}`\n\n")
        fp.write(f"- **Timestamp (UTC)**: `{now_iso}`\n")
        fp.write(f"- **Git Commit**: `{prov['git_commit'][:12]}` (`dirty={prov['git_dirty']}`) | **Exec SHA-256**: `{(receipt['executable_sha256'] or 'N/A')[:16]}`\n")
        fp.write(f"- **Runner SHA-256**: `{(receipt['hil_runner_sha256'] or 'N/A')[:16]}` | **Scorer SHA-256**: `{(receipt['scorer_sha256'] or 'N/A')[:16]}`\n")
        fp.write(f"- **IQ SHA-256**: `{(receipt['snapshot_iq_sha256'] or 'N/A')[:16]}` | **Sidecar SHA-256**: `{(receipt['sidecar_sha256'] or 'N/A')[:16]}`\n")
        fp.write(f"- **Input Mode**: `{cfg['input_mode']}` (`rc={gates['receiver_returncode']}`, wall `{elapsed_s:.2f} s`)\n")
        fp.write(f"- **Site Record**: `{SITE_RECORD['site_record_id']}` (`{SITE_RECORD['lat_deg']}, {SITE_RECORD['lon_deg']}, {SITE_RECORD['alt_m']} m`, scorer-only; `{SITE_RECORD['arp_offset_note']}`)\n\n")
        fp.write("| Metric | Measured Value | Gate |\n| :--- | :--- | :--- |\n")
        fp.write(f"| Transport Status / Drops | `{gates['transport_status']}` (`drops={parsed['usb_drops']}`) | Independent |\n")
        fp.write(f"| Frame Sync SVs | `{gates['num_frame_sync_svs']}` (`{', '.join(parsed['frame_sync_svs'])}`) | `{'PASS' if gates['gate1_frame_sync_pass'] else 'FAIL'}` |\n")
        fp.write(f"| Decoded Nav SVs | `{gates['num_nav_ephem_svs']}` (`{parsed['decoded_subframes']}` CRC-24Q pages / `{parsed['unique_nav_issues_count']}` unique issues) | `{'PASS' if gates['gate2_nav_decode_pass'] else 'FAIL'}` |\n")
        fp.write(f"| Autonomous Eligible Fixes / Total | `{gates['fixes_autonomous_eligible']}` / `{gates['fixes_total']}` (`TTFF={gates['ttff_s']} s`) | Causal + Unaided |\n")
        fp.write(f"| Autonomous 2D (RMS / Med / P95) | `{gates['err_2d_autonomous']['rms_m']} / {gates['err_2d_autonomous']['median_m']} / {gates['err_2d_autonomous']['p95_m']} m` | Diagnostic |\n")
        fp.write(f"| Autonomous 3D (RMS / Med / P95) | `{gates['err_3d_autonomous']['rms_m']} / {gates['err_3d_autonomous']['median_m']} / {gates['err_3d_autonomous']['p95_m']} m` | `{'PASS' if gates['gate3_pos_accuracy_pass'] else 'FAIL'}` (`< {gates['max_pos_error_gate_m']} m`) |\n")
        fp.write(f"| All-Fix Diagnostic 2D / 3D RMS | `{gates['err_2d_all']['rms_m']} m` / `{gates['err_3d_all']['rms_m']} m` (`N={gates['err_3d_all']['count']}`) | Diagnostic |\n")
        fp.write(f"| 1 Hz Decimated 2D / 3D RMS | `{gates['err_2d_1hz']['rms_m']} m` / `{gates['err_3d_1hz']['rms_m']} m` (`N={gates['err_3d_1hz']['count']}`) | Common cadence |\n")
        fp.write(f"| **Overall Gate** | **`{'PASS' if gates['overall_pass'] else 'FAIL'}`** | **Receipt Complete: `{gates['receipt_complete']}`** |\n")
    return receipt


def main():
    parser = argparse.ArgumentParser(description=f"Rev 2.2 Bound HIL Runner for {REPO_DIR_NAME} ({SIGNAL_NAME})")
    parser.add_argument("-M", "--mode", default="realtime", choices=["realtime", "post-proc"])
    parser.add_argument("--use-snapshot", action="store_true")
    parser.add_argument("--snapshot-path", "--snapshot", dest="snapshot_path", default=DEFAULT_SNAPSHOT)
    parser.add_argument("--freq-hz", type=float, default=DEFAULT_FC_HZ)
    parser.add_argument("--filter-bw", type=float, default=None, help="Optional HackRF analog baseband filter BW [Hz]")
    parser.add_argument("--duration", type=float, default=DEFAULT_DURATION_S)
    parser.add_argument("--max-pos-error", type=float, default=DEFAULT_MAX_POS_ERROR_M)
    parser.add_argument("--almanac", default=None)
    parser.add_argument("--serial", default=None)
    parser.add_argument("--output-dir", default=None, help="Optional per-run output directory")
    args = parser.parse_args()

    if not os.path.isfile(BIN_PATH):
        print(f"[ERROR] Receiver binary not found: {BIN_PATH}", file=sys.stderr)
        sys.exit(1)

    # Capture git provenance BEFORE writing any logs, plots, or summary outputs
    prov = scorer.get_repo_provenance(REPO_ROOT)

    input_mode = "file_replay" if (args.mode == "post-proc" or args.use_snapshot) else "native_usb"

    if input_mode == "native_usb":
        if not SUPPORTS_NATIVE_HACKRF:
            print(f"[ERROR] {REPO_DIR_NAME} does not yet implement native HackRF capture (pending S4).", file=sys.stderr)
            sys.exit(2)
        ok, info = check_hackrf_device(args.serial)
        if not ok:
            print(f"[ERROR] HackRF device open check failed: {info}", file=sys.stderr)
            sys.exit(2)
        snapshot_path = None
    else:
        snapshot_path = args.snapshot_path
        if not os.path.isfile(snapshot_path):
            print(f"[ERROR] Snapshot IQ file not found: {snapshot_path}", file=sys.stderr)
            sys.exit(1)

    out_root = args.output_dir or os.path.join(REPO_ROOT, "tests", "output")
    os.makedirs(out_root, exist_ok=True)
    native_json = os.path.join(out_root, f"{REPO_NAME}_native_telemetry.json")
    s3_jsonl = os.path.join(out_root, f"{REPO_NAME}_s3_provenance.jsonl")
    for p in (native_json, s3_jsonl):
        if p and os.path.isfile(p):
            os.remove(p)

    cmd = build_receiver_cmd(
        input_mode=input_mode,
        snapshot_path=snapshot_path,
        fs_hz=DEFAULT_FS_HZ,
        duration_s=args.duration,
        native_json_path=native_json,
        almanac_file=args.almanac,
        bias_tee=True,
        serial=args.serial,
        fc_hz=args.freq_hz,
        s3_jsonl_path=s3_jsonl,
        filter_bw_hz=args.filter_bw,
    )
    print(f"[HIL {input_mode.upper()}] {' '.join(cmd)}")
    rc, out, err, elapsed_s = run_cmd(cmd, timeout=max(180, int(args.duration * 6)))

    log_path = os.path.join(out_root, f"{REPO_NAME}_live_run.log")
    with open(log_path, "w", encoding="utf-8") as fp:
        fp.write(f"CMD: {' '.join(cmd)}\nRC: {rc}\n")
        fp.write(out)
        if err:
            fp.write("\n--- STDERR ---\n" + err)

    parsed = parse_telemetry(
        out,
        err,
        native_json_path=native_json,
        jsonl_path=(s3_jsonl if os.path.isfile(s3_jsonl) else None),
    )
    expected_min_pairs = int(args.duration * DEFAULT_FS_HZ * 0.99) if input_mode == "native_usb" else 1
    gates = evaluate_gates(
        parsed,
        site_record=SITE_RECORD,
        max_pos_error_m=args.max_pos_error,
        input_mode=input_mode,
        receiver_rc=rc,
        expected_min_pairs=expected_min_pairs,
    )
    cfg = {
        "input_mode": input_mode,
        "snapshot_path": snapshot_path,
        "fs_hz": DEFAULT_FS_HZ,
        "fc_hz": args.freq_hz,
        "duration_s": args.duration,
    }
    json_out = os.path.join(args.output_dir, f"{REPO_NAME}_summary.json") if args.output_dir else os.path.join(REPO_ROOT, "examples", f"{REPO_NAME}_hackrf1_realtime_hil_summary.json")
    plot_outs = [os.path.join(out_root, f"{REPO_NAME}_hackrf1_realtime_hil.png")]
    if not args.output_dir:
        plot_outs.append(os.path.join(REPO_ROOT, "examples", f"{REPO_NAME}_hackrf1_realtime_hil.png"))

    receipt = save_outputs(
        parsed=parsed,
        gates=gates,
        cfg=cfg,
        plot_paths=plot_outs,
        csv_path=os.path.join(out_root, f"{REPO_NAME}_telemetry_summary.csv"),
        md_path=os.path.join(out_root, "hackrf1_live_test_report.md"),
        json_path=json_out,
        elapsed_s=elapsed_s,
        cmd_used=cmd,
        prov=prov,
    )
    print(json.dumps({
        "repo": receipt["repo"],
        "input_mode": receipt["input_mode"],
        "rc": rc,
        "transport": receipt["transport_status"],
        "tracked_svs": len(receipt["tracked_svs"]),
        "mean_cn0_dbhz": receipt["mean_cn0_dbhz"],
        "frame_sync_svs": len(receipt["frame_sync_svs"]),
        "nav_ephem_svs": len(receipt["nav_ephem_svs"]),
        "auto_fixes": receipt["fixes_autonomous_eligible"],
        "total_fixes": receipt["fixes_total"],
        "ttff_s": receipt["ttff_s"],
        "auto_2d_rms_m": receipt["err_2d_autonomous"]["rms_m"],
        "auto_3d_rms_m": receipt["err_3d_autonomous"]["rms_m"],
        "hz1_3d_rms_m": receipt["err_3d_1hz"]["rms_m"],
        "overall_pass": receipt["overall_pass"],
    }, indent=2))
    sys.exit(0 if receipt["overall_pass"] else 1)


if __name__ == "__main__":
    main()
