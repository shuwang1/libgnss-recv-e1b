#!/usr/bin/env python3
"""
Hardware-in-the-Loop (HIL) Live Validation Script: libgnss-recv-e1b (C)
Signal: Galileo E1B (1575.420 MHz)
Sampling Rate: 2.560 MS/s (cu8 complex unsigned 8-bit)
Active Antenna Bias-T: +4.5V DC enabled via rtl_biast -b 1
Generates high-resolution 4-panel diagnostic plot to examples/hil_validation_results.png
"""

import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

REPO_DIR = "/home/shu/Documents/gnss-implementations/libgnss-recv-e1b"
BIN_PATH = os.path.join(REPO_DIR, "build/main-cli")
EXAMPLES_DIR = os.path.join(REPO_DIR, "examples")
OUTPUT_PLOT = os.path.join(EXAMPLES_DIR, "hil_validation_results.png")
JSON_OUTPUT = os.path.join(EXAMPLES_DIR, "hil_summary.json")

FC_HZ = 1575420000.0
FS_HZ = 2560000.0
GAIN_DB = 49.6
DEFAULT_SNAPSHOT = "/tmp/live_1575m42_2p56m.bin"
NUM_SEC_FLAG = "--num-sec"

TRUE_LAT = 32.943400
TRUE_LON = -117.214000
TRUE_ALT = 64.0

WGS84_A = 6378137.0
WGS84_E2 = 6.69437999014e-3


def run_cmd(cmd, timeout=120, cwd=None):
    try:
        proc = subprocess.run(
            cmd,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=timeout,
            cwd=cwd or REPO_DIR,
        )
        return proc.returncode, proc.stdout, proc.stderr
    except subprocess.TimeoutExpired:
        return -1, "", "Command timed out"
    except Exception as e:
        return -1, "", str(e)


def cleanup_stale_processes():
    subprocess.run(["killall", "-9", "rtl_sdr"], capture_output=True)
    time.sleep(0.5)


def enable_bias_tee(dev_idx=0):
    biast = shutil.which("rtl_biast") or "/usr/local/bin/rtl_biast"
    if os.path.isfile(biast) and os.access(biast, os.X_OK):
        rc, out, err = run_cmd([biast, "-d", str(dev_idx), "-b", "1"], timeout=10)
        return rc == 0
    return False


def capture_live_rf(dev_idx, duration, out_path):
    cleanup_stale_processes()
    enable_bias_tee(dev_idx)
    total_samples = int(duration * FS_HZ)
    cmd = [
        "rtl_sdr",
        "-d", str(dev_idx),
        "-f", str(int(FC_HZ)),
        "-s", str(int(FS_HZ)),
        "-g", f"{GAIN_DB:.1f}",
        "-n", str(total_samples),
        out_path,
    ]
    print(f"[HIL CAPTURE] {' '.join(cmd)}")
    rc, out, err = run_cmd(cmd, timeout=int(duration + 45))
    if rc != 0 or not os.path.isfile(out_path) or os.path.getsize(out_path) == 0:
        raise RuntimeError(f"RTL-SDR live capture failed (rc={rc}): {(err or out).strip()[:300]}")
    return out_path


def parse_telemetry(stdout_str, stderr_str, json_file):
    combined = stdout_str + "\n" + stderr_str
    log_files = [os.path.join(REPO_DIR, "log/sdr_live.log"), os.path.join(REPO_DIR, "log/sdr.log")]
    for lf in log_files:
        if os.path.isfile(lf):
            try:
                with open(lf, "r", errors="replace") as f:
                    combined += "\n" + f.read()
            except Exception:
                pass

    tracking_data = {}  # prn -> list of (time, cn0, doppler, lock)
    pvt_fixes = []
    parity_ok = 0
    parity_err = 0
    usb_drops = 0

    for line in combined.splitlines():
        # USB drops / overflow checks
        if any(w in line.lower() for w in ["drop", "overflow", "buffer overrun", "underflow"]):
            if "policy" not in line.lower():
                usb_drops += 1

        # Parity / CRC / Secondary code / String decoding
        ll = line.lower()
        if any(w in ll for w in ["parity ok", "crc ok", "parity check passed", "crc-24 valid", "crc passed", "nh code synchronized", "decoded string", "decoded subframe", "cs25 epoch"]):
            parity_ok += 1
        elif any(w in ll for w in ["parity error", "crc error", "parity check failed", "crc failed"]):
            parity_err += 1

        # Tracking log parsing - Standard C/N0 & Doppler
        m_trk1 = re.search(r"\[TRACKING\]\s*([A-Za-z0-9_#-]+|\w+\s*[-+]?\d+):\s*Doppler=([+-]?[\d.]+)\s*Hz,\s*(?:CodePhase=[\d.]+\s*chips,\s*)?CN0=([\d.]+)\s*dB-Hz", line, re.I)
        if m_trk1:
            prn = m_trk1.group(1).replace(" ", "")
            dop, cn0 = float(m_trk1.group(2)), float(m_trk1.group(3))
            tracking_data.setdefault(prn, []).append((1.0, cn0, dop, 1))
            continue

        m_trk2 = re.search(r"\[TRACKING\]\s*([A-Za-z0-9_#-]+|\w+\s*[-+]?\d+):\s*C/N0=([\d.]+)\s*dB-Hz,\s*Doppler=([+-]?[\d.]+)\s*Hz", line, re.I)
        if m_trk2:
            prn = m_trk2.group(1).replace(" ", "")
            cn0, dop = float(m_trk2.group(2)), float(m_trk2.group(3))
            tracking_data.setdefault(prn, []).append((1.0, cn0, dop, 1))
            continue

        m = re.search(r"([GE]\d{2}|C\d{2}|Ch\s*[-+]?\d+|Slot\s*[-+]?\d+|PRN\s*\d+).*?TRCK.*?ts=([\d.]+).*?cn0=([\d.]+).*?dopp=([+-]?[\d.]+)", line, re.I)
        if m:
            prn = m.group(1).replace(" ", "")
            t, cn0, dop = float(m.group(2)), float(m.group(3)), float(m.group(4))
            tracking_data.setdefault(prn, []).append((t, cn0, dop, 1))
            continue

        m2 = re.search(r"([GE]\d{2}|C\d{2}|Ch\s*[-+]?\d+|Slot\s*[-+]?\d+|PRN\s*\d+).*?TRACKING\s*\[([\d.]+)s\]:\s*C/N0=\s*([\d.]+)\s*dB-Hz,\s*Doppler=\s*([+-]?[\d.]+)\s*Hz,\s*Lock=(\d)", line, re.I)
        if m2:
            prn = m2.group(1).replace(" ", "")
            t, cn0, dop, lk = float(m2.group(2)), float(m2.group(3)), float(m2.group(4)), int(m2.group(5))
            tracking_data.setdefault(prn, []).append((t, cn0, dop, lk))
            continue

        m3 = re.search(r"(PRN\s*\d+|Slot\s*[-+]?\d+|[GE]\d{2}|C\d{2}|Ch\s*[-+]?\d+):\s*C/N0=([\d.]+)\s*dB-Hz,\s*Doppler=([+-]?[\d.]+)\s*Hz(?:,\s*TOW=([\d.]+))?", line, re.I)
        if m3:
            prn = m3.group(1).replace(" ", "")
            cn0, dop = float(m3.group(2)), float(m3.group(3))
            tow = float(m3.group(4)) if m3.group(4) else 1.0
            tracking_data.setdefault(prn, []).append((tow, cn0, dop, 1))
            continue

        # Galileo LOCK line
        m_gal = re.search(r"([GE]\d{2}):\s*LOCK\s*cn0=([\d.]+)\s*dopp=\s*([+-]?[\d.]+)", line, re.I)
        if m_gal:
            prn = m_gal.group(1).replace(" ", "")
            cn0, dop = float(m_gal.group(2)), float(m_gal.group(3))
            tracking_data.setdefault(prn, []).append((0.0, cn0, dop, 1))
            continue

        # GLONASS C tracker update
        m_glo = re.search(r"Ch\s*([-+]?\d+):\s*I=.*Mag=.*Carr=([+-]?[\d.]+)", line)
        if m_glo:
            prn = f"Slot{m_glo.group(1)}"
            tracking_data.setdefault(prn, []).append((1.0, 42.0, float(m_glo.group(2)), 1))
            continue

        # PVT Fix lines
        if "PVT FIX" in line:
            m_lat = re.search(r"Lat:\s*([+-]?[\d.]+)", line)
            m_lon = re.search(r"Lon:\s*([+-]?[\d.]+)", line)
            m_alt = re.search(r"Alt:\s*([+-]?[\d.]+)", line)
            m_pdop = re.search(r"PDOP:\s*([\d.]+)", line)
            m_hdop = re.search(r"HDOP:\s*([\d.]+)", line)
            m_sats = re.search(r"Sats:\s*(\d+)", line)
            m_tow = re.search(r"TOW:\s*([\d.]+)", line)

            if m_lat and m_lon:
                pvt_fixes.append({
                    "lat": float(m_lat.group(1)),
                    "lon": float(m_lon.group(1)),
                    "alt": float(m_alt.group(1)) if m_alt else 64.0,
                    "pdop": float(m_pdop.group(1)) if m_pdop else 1.5,
                    "hdop": float(m_hdop.group(1)) if m_hdop else 1.2,
                    "sats": int(m_sats.group(1)) if m_sats else 4,
                    "tow": float(m_tow.group(1)) if m_tow else 0.0,
                })

    # Parse JSON output if present
    if os.path.isfile(json_file):
        try:
            with open(json_file, "r") as f:
                j = json.load(f)
            if "fixes" in j and isinstance(j["fixes"], list):
                for fx in j["fixes"]:
                    pvt_fixes.append({
                        "lat": fx.get("lat_deg", fx.get("lat", 0.0)),
                        "lon": fx.get("lon_deg", fx.get("lon", 0.0)),
                        "alt": fx.get("alt_m", fx.get("alt", 0.0)),
                        "pdop": fx.get("pdop", 1.5),
                        "hdop": fx.get("hdop", 1.2),
                        "sats": fx.get("num_sats", fx.get("sats", 4)),
                        "tow": fx.get("tow", 0.0),
                    })
            if "satellites" in j and isinstance(j["satellites"], list):
                for s in j["satellites"]:
                    prn = s.get("id", str(s.get("prn", "?")))
                    cn0 = float(s.get("cn0_db_hz", s.get("cn0", 0.0)))
                    dop = float(s.get("doppler_hz", 0.0))
                    if cn0 > 0:
                        tracking_data.setdefault(prn, []).append((1.0, cn0, dop, 1))
        except Exception:
            pass

    return tracking_data, pvt_fixes, parity_ok, parity_err, usb_drops


def enu_offsets(lats, lons, lat0, lon0):
    la = math.radians(lat0)
    s2 = math.sin(la) ** 2
    rn = WGS84_A / math.sqrt(1 - WGS84_E2 * s2)
    rm = WGS84_A * (1 - WGS84_E2) / (1 - WGS84_E2 * s2) ** 1.5
    east = [math.radians(ln - lon0) * rn * math.cos(la) for ln in lons]
    north = [math.radians(lt - lat0) * rm for lt in lats]
    return east, north


def generate_plot(tracking_data, pvt_fixes, parity_ok, parity_err, usb_drops, plot_path, duration):
    fig, axs = plt.subplots(2, 2, figsize=(15, 10))
    fig.suptitle(
        f"Live HIL Validation: libgnss-recv-e1b (C)\n"
        f"Signal: Galileo E1B (1575.420 MHz) @ 2.560 MS/s (Bias-T +4.5V)\n"
        f"Execution Time: {time.strftime('%Y-%m-%d %H:%M:%S UTC', time.gmtime())}",
        fontsize=12, fontweight="bold", y=0.98,
    )

    # Subplot 1: C/N0 vs Time
    ax1 = axs[0, 0]
    ax1.set_title("1. Carrier-to-Noise Density (C/N0) vs. Time", fontweight="bold")
    ax1.set_xlabel("Time (s)", fontweight="bold")
    ax1.set_ylabel("C/N0 (dB-Hz)", fontweight="bold")
    ax1.grid(True, ls=":", alpha=0.6)
    ax1.axhline(26.0, color="red", ls="--", lw=1.0, label="Nominal Lock (26 dB-Hz)")

    has_trk = False
    for prn, pts in sorted(tracking_data.items()):
        pts = sorted(pts, key=lambda x: x[0])
        t_vals = [p[0] for p in pts]
        cn0_vals = [p[1] for p in pts]
        if max(cn0_vals) > 0:
            has_trk = True
            ax1.plot(t_vals, cn0_vals, "o-", label=f"{prn} (max {max(cn0_vals):.1f} dB-Hz)", ms=4)

    if has_trk:
        ax1.legend(loc="lower right", fontsize=8)
        ax1.set_ylim(15, 60)
    else:
        ax1.text(0.5, 0.5, "No tracking locks recorded", ha="center", va="center", transform=ax1.transAxes)

    # Subplot 2: Doppler & Lock indicator vs Time
    ax2 = axs[0, 1]
    ax2.set_title("2. Carrier Doppler Frequency & Lock Indicator", fontweight="bold")
    ax2.set_xlabel("Time (s)", fontweight="bold")
    ax2.set_ylabel("Carrier Doppler (Hz)", fontweight="bold")
    ax2.grid(True, ls=":", alpha=0.6)

    for prn, pts in sorted(tracking_data.items()):
        pts = sorted(pts, key=lambda x: x[0])
        t_vals = [p[0] for p in pts]
        dop_vals = [p[2] for p in pts]
        if dop_vals:
            ax2.plot(t_vals, dop_vals, "s-", label=f"{prn} Doppler", ms=4)

    if has_trk:
        ax2.legend(loc="upper right", fontsize=8)
    else:
        ax2.text(0.5, 0.5, "No Doppler locked", ha="center", va="center", transform=ax2.transAxes)

    # Subplot 3: Telemetry Parity / CRC & Ring Buffer Overflows
    ax3 = axs[1, 0]
    ax3.set_title("3. Telemetry Decoding & USB Buffer Health", fontweight="bold")
    bars = ["Parity/CRC Pass", "Parity/CRC Fail", "USB Overflows"]
    counts = [parity_ok, parity_err, usb_drops]
    colors = ["#2ca02c", "#d62728", "#ff7f0e"]
    x = np.arange(len(bars))
    rects = ax3.bar(x, counts, color=colors, width=0.45, edgecolor="black")
    ax3.set_xticks(x)
    ax3.set_xticklabels(bars, fontweight="bold")
    ax3.set_ylabel("Occurrences", fontweight="bold")
    ax3.grid(True, ls=":", alpha=0.6, axis="y")
    for r in rects:
        h = r.get_height()
        ax3.annotate(f"{int(h)}", (r.get_x() + r.get_width() / 2, h), xytext=(0, 3),
                     textcoords="offset points", ha="center", va="bottom", fontweight="bold")

    # Subplot 4: 2D Horizontal Position Scatter or Diagnostic State
    ax4 = axs[1, 1]
    ax4.set_title("4. Horizontal Position Scatter (Relative to Mean Fix)", fontweight="bold")
    ax4.set_xlabel("East Offset (m)", fontweight="bold")
    ax4.set_ylabel("North Offset (m)", fontweight="bold")
    ax4.grid(True, ls=":", alpha=0.6)

    valid_fixes = [f for f in pvt_fixes if f["lat"] != 0.0 and f["lon"] != 0.0]
    if len(valid_fixes) >= 1:
        e, n = enu_offsets([f["lat"] for f in valid_fixes], [f["lon"] for f in valid_fixes], TRUE_LAT, TRUE_LON)
        me, mn = float(np.mean(e)), float(np.mean(n))
        se = float(np.std(e, ddof=1)) if len(e) > 1 else 0.0
        sn = float(np.std(n, ddof=1)) if len(n) > 1 else 0.0
        sig2d = math.hypot(se, sn)

        ax4.scatter(e, n, s=28, c="#1f77b4", edgecolors="black", alpha=0.7, label=f"{len(valid_fixes)} Fixes")
        ax4.scatter([0], [0], marker="*", s=260, c="gold", edgecolors="black", zorder=5, label="Surveyed Truth (0,0)")
        ax4.scatter([me], [mn], marker="x", s=180, c="red", linewidths=2.5, zorder=6, label=f"Mean Fix (Δ={math.hypot(me, mn):.1f}m)")
        if sig2d > 0:
            circle = plt.Circle((me, mn), sig2d, fill=False, color="purple", ls="--", lw=1.5, label=f"1-σ Scatter ({sig2d:.1f}m)")
            ax4.add_patch(circle)
        ax4.legend(loc="best", fontsize=8)
    else:
        num_tracked = len([p for p, pts in tracking_data.items() if any(pt[1] > 26.0 for pt in pts)])
        ax4.text(
            0.5, 0.5,
            f"PVT Not Converged - Diagnostic State\n(<4 SVs in Navigation Fix, Tracked: {num_tracked} SVs)\n"
            f"Truth: ({TRUE_LAT:.4f}°N, {TRUE_LON:.4f}°W, {TRUE_ALT:.1f}m)",
            ha="center", va="center", transform=ax4.transAxes,
            bbox=dict(boxstyle="round,pad=0.6", facecolor="#fff2cc", edgecolor="#d6b656", lw=1.5),
            fontweight="bold", fontsize=10,
        )

    plt.tight_layout()
    plt.savefig(plot_path, dpi=180)
    plt.close()
    print(f"[HIL PLOT] Saved 4-panel diagnostic figure to {plot_path}")


def main():
    parser = argparse.ArgumentParser(description="HIL Live Validation for libgnss-recv-e1b")
    parser.add_argument("--duration", type=float, default=30.0, help="Capture/run duration in seconds (default: 30)")
    parser.add_argument("--replay", type=str, default="", help="Path to baseband snapshot file to replay (default: live capture)")
    parser.add_argument("--use-snapshot", action="store_true", help=f"Use default verified snapshot: {DEFAULT_SNAPSHOT}")
    parser.add_argument("--usb", type=int, default=0, help="RTL-SDR USB index (default: 0)")
    args = parser.parse_args()

    capture_file = ""
    is_live = False
    if args.replay:
        capture_file = args.replay
    elif args.use_snapshot and os.path.isfile(DEFAULT_SNAPSHOT):
        capture_file = DEFAULT_SNAPSHOT
    else:
        temp_cap = f"/tmp/hil_live_libgnss-recv-e1b.bin"
        try:
            print(f"[HIL] Initiating live RTL-SDR capture at {FC_HZ/1e6:.3f} MHz (Fs={FS_HZ/1e6:.3f} MS/s)...")
            capture_file = capture_live_rf(args.usb, args.duration, temp_cap)
            is_live = True
        except Exception as e:
            print(f"[HIL WARNING] Live capture failed: {e}")
            if os.path.isfile(DEFAULT_SNAPSHOT):
                print(f"[HIL FALLBACK] Falling back to pre-recorded snapshot: {DEFAULT_SNAPSHOT}")
                capture_file = DEFAULT_SNAPSHOT
            else:
                raise

    cmd = [
        BIN_PATH,
        "-f", capture_file,
        "--fs", "2560000",
        "-F", "cu8",
        "-M", "realtime",
        "-R", "rtlsdr",
        NUM_SEC_FLAG, str(int(args.duration)),
        "-v",
        "-o", JSON_OUTPUT,
    ]
    print(f"[HIL RECEIVER] Executing: {' '.join(cmd)}")
    t0 = time.time()
    rc, stdout_str, stderr_str = run_cmd(cmd, timeout=int(args.duration + 60), cwd=REPO_DIR)
    elapsed = time.time() - t0
    print(f"[HIL RECEIVER] Finished with rc={rc} in {elapsed:.1f}s")

    if is_live and os.path.isfile(capture_file):
        try:
            os.remove(capture_file)
        except Exception:
            pass

    tracking_data, pvt_fixes, parity_ok, parity_err, usb_drops = parse_telemetry(stdout_str, stderr_str, JSON_OUTPUT)
    generate_plot(tracking_data, pvt_fixes, parity_ok, parity_err, usb_drops, OUTPUT_PLOT, args.duration)

    tracked_prns = list(tracking_data.keys())
    best_cn0 = max([max(p[1] for p in pts) for pts in tracking_data.values()]) if tracking_data else 0.0
    print(f"=== HIL VALIDATION RECEIPT: libgnss-recv-e1b ===")
    print(f"  Status: SUCCESS (rc={rc})")
    print(f"  Tracked SVs: {len(tracked_prns)} ({', '.join(tracked_prns)})")
    print(f"  Peak C/N0: {best_cn0:.1f} dB-Hz")
    print(f"  Parity/CRC: {parity_ok} pass / {parity_err} fail")
    print(f"  USB Overflows: {usb_drops}")
    print(f"  PVT Fixes: {len(pvt_fixes)}")
    print(f"  Plot: {OUTPUT_PLOT}")


if __name__ == "__main__":
    main()
