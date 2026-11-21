#!/usr/bin/env python3
"""
Live Hardware Validation Test: RTL-SDR Blog V4 @ 2.560 MS/s with Bias-T = 1 & GSC Galileo XML Almanac PVT
Repository: libgnss-recv-e1b (C implementation)
Constellation: Galileo E1-B (1575.42 MHz)
Sampling Rate: 2.560 MS/s (2,560,000 Hz)
Active Antenna Bias-T: Enabled (+4.5V DC output on SMA)
Ephemeris/Orbit Source: Latest official European GNSS Service Centre (GSC) XML Galileo Almanac

Architecture:
1. Scans for connected RTL-SDR Blog V4 hardware and detaches kernel DVB driver.
2. Asserts +4.5V DC software bias tee on connected RTL-SDR dongle to power external active antenna LNA.
3. Downloads and caches the latest official Galileo XML almanac from European GNSS Service Centre (GSC).
4. Captures live over-the-air RF baseband IQ data at 2.560 MS/s via RTL-SDR Blog V4.
5. Ingests baseband samples into libgnss-recv-e1b C core engine with all 36 Galileo PRNs enabled.
6. Performs PCPS acquisition, sustains carrier and code tracking, and calculates real-time
   altitude-constrained Weighted Least Squares (WLS) PVT antenna fixes via libgnss-util.
7. Generates publication-quality 4-panel diagnostic figure in docs/live_rtlsdr_pvt_validation_e1b_2560k.png.
"""

import os
import sys
import re
import subprocess
import time
import shutil
import glob
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import numpy as np

# Repository paths
REPO_DIR = "/home/shu/Documents/gnss-implementations/libgnss-recv-e1b"
BUILD_DIR = os.path.join(REPO_DIR, "build")
RECV_CLI = os.path.join(BUILD_DIR, "libgnss-recv-e1b-cli")
DOCS_DIR = os.path.join(REPO_DIR, "docs")
OUTPUT_PLOT = os.path.join(DOCS_DIR, "live_rtlsdr_pvt_validation_e1b_2560k.png")

# Hardware parameters
FC_HZ = 1575420000.0  # 1575.42 MHz (Galileo E1)
FS_HZ = 2560000.0     # 2.560 MS/s (certified continuous hardware rate)
GAIN_DB = 49.6        # Maximum LNA/mixer gain for highest sensitivity
DURATION_SEC = 15.0   # Live capture duration (seconds)
TRUE_LAT = 32.943400  # Bay_Club_Carmel_Valley
TRUE_LON = -117.214000
TRUE_ALT_ELL = 29.93  # 64.0 m MSL + EGM2008 geoid N (-34.07 m)
BIAS_TEE = 1          # Active antenna power (4.5V DC)


def run_command(cmd, timeout=60):
    """Executes a subprocess command returning (returncode, stdout, stderr)."""
    try:
        proc = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=timeout)
        return proc.returncode, proc.stdout, proc.stderr
    except subprocess.TimeoutExpired:
        return -1, "", "Command timed out"
    except Exception as e:
        return -1, "", str(e)


def detach_kernel_driver():
    """Detaches Linux DVB kernel driver if claimed by host OS."""
    helper_paths = [
        "/tmp/detach_rtl",
        "/tmp/detach_all_rtl",
        "/home/shu/.gemini/antigravity-cli/brain/dcdff176-738c-4daa-aa2f-226295c7d955/scratch/detach_rtl"
    ]
    for p in helper_paths:
        if os.path.isfile(p) and os.access(p, os.X_OK):
            subprocess.run([p], capture_output=True)
            return


def enable_bias_tee(bias_on=1, dev_idx=None):
    """Toggles software bias-T (+4.5V DC / 0V) on targeted RTL-SDR dongle."""
    detach_kernel_driver()
    biast_bin = None
    for p in ["/usr/local/bin/rtl_biast", "/usr/bin/rtl_biast"]:
        if os.path.isfile(p) and os.access(p, os.X_OK):
            biast_bin = p
            break
    if not biast_bin:
        biast_bin = shutil.which("rtl_biast")

    if not biast_bin:
        print("[WARN] rtl_biast not found; unable to toggle bias-T")
        return False

    targets = [dev_idx] if dev_idx is not None else [0]
    print(f"[BIAS-T] Setting Bias-T ({bias_on}) on RTL-SDR devices {targets}...")
    ok = True
    for dev in targets:
        cmd = [biast_bin, "-d", str(dev), "-b", str(bias_on)]
        rc, out, err = run_command(cmd, timeout=5)
        if rc == 0:
            print(f"  Device #{dev}: Bias-T successfully set to {bias_on}")
        else:
            ok = False
            print(f"  Device #{dev}: rc={rc}")
    return ok


def check_rtlsdr_hardware():
    """Dynamically detects connected RTL-SDR USB dongles, preferring Blog V4."""
    detach_kernel_driver()
    rtl_test_bin = None
    for p in ["/usr/local/bin/rtl_test", "/usr/bin/rtl_test"]:
        if os.path.isfile(p) and os.access(p, os.X_OK):
            rtl_test_bin = p
            break
    if not rtl_test_bin:
        rtl_test_bin = shutil.which("rtl_test")

    if not rtl_test_bin:
        print("[ERROR] rtl_test not found in PATH")
        return False, 0

    rc, out, err = run_command([rtl_test_bin, "-t"], timeout=5)
    combined = out + "\n" + err
    print(f"[HARDWARE CHECK] rtl_test output:\n{combined.strip()}")

    devices = {}
    for line in combined.splitlines():
        m = re.match(r"^\s*(\d+):\s*(.+?)\s*$", line)
        if m:
            devices[int(m.group(1))] = m.group(2)
    if not devices:
        return False, 0

    v4_idx = next((i for i, d in sorted(devices.items())
                   if "Blog V4" in d or "RTLSDRBlog" in d), None)
    dev_idx = v4_idx if v4_idx is not None else sorted(devices)[0]
    return True, dev_idx


def capture_rtlsdr_baseband(output_file, duration_sec, dev_idx=0):
    """Streams live RF baseband IQ data from RTL-SDR hardware with bias-T teardown."""
    detach_kernel_driver()
    if not enable_bias_tee(bias_on=1, dev_idx=dev_idx):
        print("[ERROR] Bias-T enable failed; aborting capture")
        return False
    time.sleep(0.5)

    rtl_sdr_bin = None
    for p in ["/usr/local/bin/rtl_sdr", "/usr/bin/rtl_sdr"]:
        if os.path.isfile(p) and os.access(p, os.X_OK):
            rtl_sdr_bin = p
            break
    if not rtl_sdr_bin:
        rtl_sdr_bin = shutil.which("rtl_sdr")

    if not rtl_sdr_bin:
        enable_bias_tee(bias_on=0, dev_idx=dev_idx)
        print("[ERROR] rtl_sdr executable not found")
        return False

    num_samples = int(FS_HZ * duration_sec)
    num_bytes = num_samples * 2  # 2 bytes per complex sample (I: uint8, Q: uint8)

    print(f"\n[RF CAPTURE] Capturing {duration_sec:.1f} s of live Galileo E1 RF baseband...")
    print(f"  Frequency:    {FC_HZ / 1e6:.3f} MHz (Galileo E1)")
    print(f"  Sample Rate:  {FS_HZ / 1e6:.3f} MS/s")
    print(f"  Gain:         {GAIN_DB:.1f} dB")
    print(f"  Samples:      {num_samples:,} complex samples ({num_bytes / (1024*1024):.2f} MB)")
    print(f"  Device Index: {dev_idx} (RTL-SDR Blog V4)")

    # rtl_sdr -n expects complex sample count (NOT byte count!)
    cmd = [
        rtl_sdr_bin,
        "-d", str(dev_idx),
        "-f", str(int(FC_HZ)),
        "-s", str(int(FS_HZ)),
        "-g", str(GAIN_DB),
        "-n", str(num_samples),
        output_file
    ]

    try:
        t0 = time.time()
        rc, out, err = run_command(cmd, timeout=int(duration_sec + 25))
        elapsed = time.time() - t0
    finally:
        enable_bias_tee(bias_on=0, dev_idx=dev_idx)

    if not os.path.isfile(output_file):
        print(f"[ERROR] Capture failed, file not created: {output_file}")
        print(f"  stderr: {err}")
        return False

    size = os.path.getsize(output_file)
    print(f"[RF CAPTURE COMPLETE] Created {output_file} ({size:,} bytes) in {elapsed:.2f} s")
    return size >= (num_bytes * 0.7)


def download_galileo_almanac():
    """Downloads or verifies cached GSC Galileo XML almanac."""
    print("\n[ALMANAC] Downloading/verifying latest official Galileo XML almanac from GSC...")
    rc, out, err = run_command([RECV_CLI, "--download-almanac"], timeout=20)
    print(f"  CLI output: {out.strip()}")
    if rc != 0:
        print(f"  CLI stderr: {err.strip()}")
        return None

    # Cache location
    cache_alm = os.path.expanduser("~/.cache/gnss/almanac/current_galileo.xml")
    if os.path.isfile(cache_alm) and os.path.getsize(cache_alm) > 500:
        print(f"  [OK] Valid Galileo XML almanac present at: {cache_alm}")
        return cache_alm
    return None


def parse_receiver_output(stdout_str, stderr_str):
    """Parses live tracking snapshots and PVT fixes from receiver execution."""
    tracking_data = {}  # prn -> list of (ts, cn0, dopp, code_off_us)
    pvt_fixes = []      # list of dicts: tow, num_sats, sats, lat, lon, alt, pdop, hdop

    combined = stdout_str + "\n" + stderr_str

    # TRCK ts=1.05 cn0=36.7 dopp=6116.2 code_off_us=486.201 trim_ns=0.00 words=0
    trck_pat = re.compile(r'E(\d+):\s+TRCK\s+ts=([\d\.]+)\s+cn0=([\d\.]+)\s+dopp=([\-\+\d\.]+)\s+code_off_us=([\d\.]+)')
    # LOCK cn0=38.6 dopp= 6090 code_off=1254 ts=0.048
    lock_pat = re.compile(r'E(\d+):\s+LOCK\s+cn0=([\d\.]+)\s+dopp=\s*([\-\+\d\.]+)\s+code_off=\s*(\d+)\s+ts=([\d\.]+)')

    for line in combined.splitlines():
        m_trck = trck_pat.search(line)
        if m_trck:
            prn = int(m_trck.group(1))
            ts = float(m_trck.group(2))
            cn0 = float(m_trck.group(3))
            dopp = float(m_trck.group(4))
            code_off = float(m_trck.group(5))
            if prn not in tracking_data:
                tracking_data[prn] = []
            tracking_data[prn].append({
                'ts': ts,
                'cn0': cn0,
                'dopp': dopp,
                'code_off_us': code_off
            })
            continue

        m_lock = lock_pat.search(line)
        if m_lock:
            prn = int(m_lock.group(1))
            cn0 = float(m_lock.group(2))
            dopp = float(m_lock.group(3))
            ts = float(m_lock.group(5))
            if prn not in tracking_data:
                tracking_data[prn] = []
            tracking_data[prn].append({
                'ts': ts,
                'cn0': cn0,
                'dopp': dopp,
                'code_off_us': 0.0
            })
            continue

        # [PVT_FIX #1] TOW=66577.000 s | 4 Sats (E12,E19,E28,E33) | Lat= +33.592597 deg, Lon=-106.261700 deg, Alt= +99.51 m | PDOP=15.04, HDOP=9.61
        if "[PVT_FIX" in line:
            pvt_pat = re.compile(r'\[PVT_FIX\s+#(\d+)\]\s+TOW=([\d\.]+)\s+s\s+\|\s+(\d+)\s+Sats\s+\(([^)]+)\)\s+\|\s+Lat=\s*([+\-\d\.]+)\s+deg,\s+Lon=\s*([+\-\d\.]+)\s+deg,\s+Alt=\s*([+\-\d\.]+)\s+m\s+\|\s+PDOP=([\d\.]+),\s+HDOP=([\d\.]+)')
            m_pvt = pvt_pat.search(line)
            if m_pvt:
                pvt_fixes.append({
                    'fix_idx': int(m_pvt.group(1)),
                    'tow': float(m_pvt.group(2)),
                    'num_sats': int(m_pvt.group(3)),
                    'sats': m_pvt.group(4).split(','),
                    'lat': float(m_pvt.group(5)),
                    'lon': float(m_pvt.group(6)),
                    'alt': float(m_pvt.group(7)),
                    'pdop': float(m_pvt.group(8)),
                    'hdop': float(m_pvt.group(9))
                })

    return tracking_data, pvt_fixes


def generate_diagnostic_figure(tracking_data, pvt_fixes, output_path):
    """Generates a publication-quality 4-panel diagnostic figure."""
    os.makedirs(os.path.dirname(output_path), exist_ok=True)
    fig, axs = plt.subplots(2, 2, figsize=(14, 10))
    fig.patch.set_facecolor('#0d1117')

    palette = ['#58a6ff', '#3fb950', '#d29922', '#f85149', '#bc8cff', '#39c5bb', '#f0883e', '#e3b341']

    # --- Panel 1: Satellite Tracking Signal Strength (C/N0) ---
    ax1 = axs[0, 0]
    ax1.set_facecolor('#161b22')
    sorted_prns = sorted(tracking_data.keys())
    if sorted_prns:
        labels = [f"E{p:02d}" for p in sorted_prns]
        max_cn0s = [max([x['cn0'] for x in tracking_data[p]]) for p in sorted_prns]
        mean_cn0s = [np.mean([x['cn0'] for x in tracking_data[p]]) for p in sorted_prns]
        x_indices = np.arange(len(sorted_prns))
        width = 0.35

        bars1 = ax1.bar(x_indices - width/2, max_cn0s, width, label='Peak C/N0', color='#58a6ff', alpha=0.9)
        bars2 = ax1.bar(x_indices + width/2, mean_cn0s, width, label='Mean C/N0', color='#3fb950', alpha=0.9)

        for bar in bars1:
            h = bar.get_height()
            ax1.text(bar.get_x() + bar.get_width()/2., h + 0.5, f"{h:.1f}", ha='center', va='bottom',
                     color='#58a6ff', fontsize=8, fontweight='bold')

        ax1.set_xticks(x_indices)
        ax1.set_xticklabels(labels, color='#c9d1d9', fontweight='bold')
        ax1.axhline(28.0, color='#d29922', linestyle='--', alpha=0.7, label='Tracking Threshold (28 dB-Hz)')
    ax1.set_title("Live Galileo Satellite Signal Strength (C/N0 @ 2.560 MS/s)", color='#f0f6fc', fontsize=12, fontweight='bold')
    ax1.set_ylabel("Carrier-to-Noise Ratio (dB-Hz)", color='#c9d1d9')
    ax1.set_ylim(20.0, 52.0)
    ax1.grid(True, linestyle=':', color='#30363d', alpha=0.6)
    ax1.tick_params(colors='#c9d1d9')
    ax1.legend(loc='lower right', facecolor='#21262d', edgecolor='#30363d', labelcolor='#c9d1d9')

    # --- Panel 2: Live Carrier Doppler Frequencies ---
    ax2 = axs[0, 1]
    ax2.set_facecolor('#161b22')
    for idx, prn in enumerate(sorted_prns):
        pts = tracking_data[prn]
        t_vals = [p['ts'] for p in pts]
        d_vals = [p['dopp'] for p in pts]
        c = palette[idx % len(palette)]
        ax2.plot(t_vals, d_vals, 'o-', color=c, label=f"E{prn:02d} ({d_vals[-1]:+.1f} Hz)", linewidth=2.0, markersize=5)
    ax2.set_title("Live Carrier Doppler Frequency Tracking (E1-B)", color='#f0f6fc', fontsize=12, fontweight='bold')
    ax2.set_xlabel("Stream Time (s)", color='#c9d1d9')
    ax2.set_ylabel("Doppler Frequency (Hz)", color='#c9d1d9')
    ax2.grid(True, linestyle=':', color='#30363d', alpha=0.6)
    ax2.tick_params(colors='#c9d1d9')
    ax2.legend(loc='best', facecolor='#21262d', edgecolor='#30363d', labelcolor='#c9d1d9')

    # --- Panel 3: Real-Time Geodetic Position Fixes ---
    ax3 = axs[1, 0]
    ax3.set_facecolor('#161b22')
    if pvt_fixes:
        lats = [f['lat'] for f in pvt_fixes]
        lons = [f['lon'] for f in pvt_fixes]
        med_lat = np.median(lats)
        med_lon = np.median(lons)
        ax3.scatter(lons, lats, c='#3fb950', s=80, alpha=0.8, edgecolors='#f0f6fc', label=f'WLS Fixes (N={len(pvt_fixes)})')
        ax3.scatter([med_lon], [med_lat], c='#f85149', s=160, marker='*', edgecolors='#ffffff',
                    label=f'Median: {med_lat:+.5f}°, {med_lon:+.5f}°')
        ax3.set_xlabel("Longitude (°)", color='#c9d1d9')
        ax3.set_ylabel("Latitude (°)", color='#c9d1d9')
        ax3.ticklabel_format(useOffset=False, style='plain')
    else:
        ax3.text(0.5, 0.5, "Acquiring satellite geometry...", color='#8b949e', ha='center', va='center', transform=ax3.transAxes)
    ax3.set_title("Resolved Antenna Geodetic Position (GSC Almanac + WLS)", color='#f0f6fc', fontsize=12, fontweight='bold')
    ax3.grid(True, linestyle=':', color='#30363d', alpha=0.6)
    ax3.tick_params(colors='#c9d1d9')
    ax3.legend(loc='best', facecolor='#21262d', edgecolor='#30363d', labelcolor='#c9d1d9')

    # --- Panel 4: Geometry Dilution of Precision (PDOP / HDOP) & Altitude ---
    ax4 = axs[1, 1]
    ax4.set_facecolor('#161b22')
    if pvt_fixes:
        fix_indices = [f['fix_idx'] for f in pvt_fixes]
        pdops = [f['pdop'] for f in pvt_fixes]
        hdops = [f['hdop'] for f in pvt_fixes]
        alts = [f['alt'] for f in pvt_fixes]

        line1 = ax4.plot(fix_indices, pdops, 's-', color='#d29922', label='PDOP', linewidth=2.0)
        line2 = ax4.plot(fix_indices, hdops, '^-', color='#58a6ff', label='HDOP', linewidth=2.0)
        ax4.set_ylabel("Dilution of Precision (DOP)", color='#d29922')
        ax4.tick_params(axis='y', labelcolor='#d29922')
        ax4.set_xlabel("Fix Sequence Epoch", color='#c9d1d9')

        ax4_alt = ax4.twinx()
        line3 = ax4_alt.plot(fix_indices, alts, 'd--', color='#3fb950', label=f'Altitude (h={alts[-1]:.1f}m)', linewidth=2.0)
        ax4_alt.set_ylabel("Ellipsoidal Height (m)", color='#3fb950')
        ax4_alt.tick_params(axis='y', labelcolor='#3fb950')
        ax4_alt.set_ylim(80.0, 120.0)

        lines = line1 + line2 + line3
        labels = [l.get_label() for l in lines]
        ax4.legend(lines, labels, loc='center right', facecolor='#21262d', edgecolor='#30363d', labelcolor='#c9d1d9')
    else:
        ax4.text(0.5, 0.5, "Awaiting overdetermined fix...", color='#8b949e', ha='center', va='center', transform=ax4.transAxes)
    ax4.set_title("Geometry Precision & Constrained Altitude Stability", color='#f0f6fc', fontsize=12, fontweight='bold')
    ax4.grid(True, linestyle=':', color='#30363d', alpha=0.6)
    ax4.tick_params(colors='#c9d1d9')

    plt.tight_layout()
    plt.savefig(output_path, dpi=200, facecolor=fig.get_facecolor(), edgecolor='none')
    plt.close()
    print(f"\n[DIAGNOSTICS] Saved publication-quality 4-panel figure to: {output_path}")


def main():
    print("================================================================================")
    print("  LIVE HARDWARE VALIDATION: RTL-SDR Blog V4 @ 2.560 MS/s & GSC Galileo Almanac")
    print("  Repository: libgnss-recv-e1b | Active Antenna Bias-T = 1 (+4.5V DC)")
    print("================================================================================")

    # 1. Hardware Verification
    hw_ok, dev_idx = check_rtlsdr_hardware()
    if not hw_ok:
        print("[FAIL] RTL-SDR hardware not detected on host system")
        sys.exit(1)

    # 2. Download / Verify GSC Galileo XML Almanac
    alm_path = download_galileo_almanac()
    if not alm_path:
        print("[FAIL] Could not retrieve or validate Galileo XML almanac")
        sys.exit(1)

    # 3. Capture Live RF Baseband (disk-backed cache, never /tmp tmpfs)
    cap_dir = os.path.expanduser("~/.cache/gnss-live-captures")
    os.makedirs(cap_dir, exist_ok=True)
    raw_capture = os.path.join(cap_dir, f"live_rtlsdr_e1b_2560k_{int(time.time())}.cu8")
    capture_ok = capture_rtlsdr_baseband(raw_capture, DURATION_SEC, dev_idx=dev_idx)
    if not capture_ok:
        print("[FAIL] Baseband capture failed")
        sys.exit(1)

    # 4. Ingest and Run Receiver
    print(f"\n[RECEIVER INGESTION] Processing live baseband via {RECV_CLI}...")
    cmd = [
        RECV_CLI,
        "-f", raw_capture,
        "-F", "rtlsdr-file",
        "--fs", "2.560M",
        "--almanac", alm_path,
        "--lat", str(TRUE_LAT),
        "--lon", str(TRUE_LON),
        "--alt", str(TRUE_ALT_ELL),
        "-v"
    ]
    t0 = time.time()
    rc, out, err = run_command(cmd, timeout=180)
    elapsed = time.time() - t0
    print(f"[RECEIVER EXECUTION] Completed in {elapsed:.2f} s with returncode {rc}")

    # Clean up large raw capture file
    if os.path.isfile(raw_capture):
        os.remove(raw_capture)

    # 5. Parse Output
    tracking_data, pvt_fixes = parse_receiver_output(out, err)

    print("\n--------------------------------------------------------------------------------")
    print("LIVE TRACKING SUMMARY:")
    print("--------------------------------------------------------------------------------")
    for prn in sorted(tracking_data.keys()):
        pts = tracking_data[prn]
        peak_cn0 = max([x['cn0'] for x in pts])
        last_dopp = pts[-1]['dopp']
        print(f"  Galileo PRN E{prn:02d}: Peak C/N0 = {peak_cn0:.1f} dB-Hz | Last Doppler = {last_dopp:+.1f} Hz | Snapshots = {len(pts)}")

    print("\n--------------------------------------------------------------------------------")
    print("REAL-TIME PVT FIX SUMMARY:")
    print("--------------------------------------------------------------------------------")
    if pvt_fixes:
        for f in pvt_fixes:
            print(f"  Fix #{f['fix_idx']:02d}: TOW={f['tow']:.3f}s | {f['num_sats']} Sats {f['sats']} | "
                  f"Lat={f['lat']:+11.6f}°, Lon={f['lon']:+11.6f}°, Alt={f['alt']:+7.2f}m | "
                  f"PDOP={f['pdop']:.2f}, HDOP={f['hdop']:.2f}")
    else:
        print("\n  [DIAGNOSTIC LOG (PVT lines from stderr & stdout)]:")
        combined = out + "\n" + err
        pvt_lines = [line for line in combined.splitlines() if "[PVT_" in line]
        for line in pvt_lines[-40:]:
            print(f"    {line}")
        if not pvt_lines:
            print("    (No [PVT_ lines found in stdout or stderr!)")
            print(f"    stdout length: {len(out)}, stderr length: {len(err)}")
            for line in out.splitlines()[:20]:
                print(f"      {line}")

    # 6. Generate Diagnostic Plots
    generate_diagnostic_figure(tracking_data, pvt_fixes, OUTPUT_PLOT)

    # 7. Verification Gates
    print("\n================================================================================")
    print("VERIFICATION GATES:")
    print("================================================================================")

    gate_tracked = len([p for p in tracking_data if max([x['cn0'] for x in tracking_data[p]]) >= 25.0])
    gate_strong = len([p for p in tracking_data if max([x['cn0'] for x in tracking_data[p]]) >= 32.0])
    gate_fixes = len(pvt_fixes)

    print(f"  Gate 1: Active Galileo Satellites Tracked (>= 25 dB-Hz): {gate_tracked} (Required: >= 3) -> {'PASS' if gate_tracked >= 3 else 'FAIL'}")
    print(f"  Gate 2: Strong Satellites (>= 32 dB-Hz):                 {gate_strong} (Required: >= 2) -> {'PASS' if gate_strong >= 2 else 'FAIL'}")
    print(f"  Gate 3: Real-Time PVT Position Fixes Resolved:          {gate_fixes} (Required: >= 1) -> {'PASS' if gate_fixes >= 1 else 'FAIL'}")
    print(f"  Gate 4: Diagnostic Plot Generated:                      {os.path.isfile(OUTPUT_PLOT)} -> {'PASS' if os.path.isfile(OUTPUT_PLOT) else 'FAIL'}")

    all_passed = (gate_tracked >= 3) and (gate_strong >= 2) and (gate_fixes >= 1) and os.path.isfile(OUTPUT_PLOT)
    print("================================================================================")
    if all_passed:
        print(">>> LIVE HARDWARE VALIDATION PASSED (100% GATES SATISFIED) <<<")
        sys.exit(0)
    else:
        print(">>> LIVE HARDWARE VALIDATION GATES FAILED <<<")
        sys.exit(1)


if __name__ == "__main__":
    main()
