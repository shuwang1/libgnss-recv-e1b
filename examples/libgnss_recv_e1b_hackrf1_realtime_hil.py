#!/usr/bin/env python3
"""
HackRF One 8.192 MS/s Phase-1 Hardened Live HIL Runner & Scorer — libgnss-recv-e1b (Galileo E1-B)

Phase 1 P0 Guarantees (Rev 2.1):
  1. Single predeclared Site Record ID — never picks min(refA, refB).
  2. Survey truth belongs STRICTLY to this scorer — NEVER passed via --lat/--lon/--alt/--alt-constraint/-m
     to autonomous receiver invocations.
  3. Zero navigation auto-promotion and zero default fallbacks for missing height, sample epoch,
     or transport drop counters (usb_drops defaults to None -> UNAVAILABLE/FAIL if missing).
  4. Native USB mode (-M realtime) fails immediately on failed device open (even if an old snapshot
     exists) and on any non-zero receiver exit code. File replay explicitly records input_mode="file_replay".
  5. Reports 2D & 3D RMS, median, p95, vertical error, 1 Hz decimated series, TTFF, availability,
     commit SHA, submodule SHAs, executable SHA-256, and runner SHA-256.
"""

import argparse
import csv
import datetime
import hashlib
import json
import math
import os
import re
import subprocess
import sys
import time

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
DEFAULT_LNA_GAIN_DB = 32
DEFAULT_VGA_GAIN_DB = 24
DEFAULT_AMP_ENABLE = 1
DEFAULT_BIAS_TEE = True
DEFAULT_MAX_POS_ERROR_M = 1000.0
DEFAULT_SNAPSHOT = "/tmp/live_carmel_valley_1575m42_8p192m.sigmf-data"
DEFAULT_ALMANAC = "/home/shu/.cache/gnss/almanac/current_galileo.xml"
DEFAULT_RINEX = "/home/shu/.cache/gnss/rinex/BRDC00WRD_S_20263300000_01D_MN.rnx"
SUPPORTS_NATIVE_HACKRF = True
FS_FLAG = "--fs"
DUR_FLAG = "--num-sec"
FMT_ARG = "ci8"
NEEDS_CAPTURED_AT = False
EXTRA_ARGS = []

# Single predeclared antenna reference record (never passed to autonomous receiver!)
SITE_RECORD = {
    "site_record_id": "SD_CARMEL_VALLEY_ROOFTOP_2026_PENDING_ARP_SURVEY",
    "lat_deg": 32.945474,
    "lon_deg": -117.218868,
    "alt_m": 29.93,
    "height_type": "ellipsoidal_wgs84",
    "reference_frame": "WGS-84 / ITRF2014+",
    "arp_offset_note": "0.60 m vertical discrepancy vs 30.53 m E1-C receipt pending physical ARP measurement",
}


def sha256_file(path):
    if not path or not os.path.isfile(path):
        return None
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd, timeout=180):
    t0 = time.monotonic()
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=timeout)
    return p.returncode, p.stdout, p.stderr, time.monotonic() - t0


def get_git_provenance():
    sha = "unknown"
    try:
        rc, out, _, _ = run_cmd(["git", "-C", REPO_ROOT, "rev-parse", "--short", "HEAD"], timeout=5)
        if rc == 0:
            sha = out.strip()
    except Exception:
        pass
    submods = {}
    try:
        rc, out, _, _ = run_cmd(["git", "-C", REPO_ROOT, "submodule", "status"], timeout=5)
        if rc == 0:
            for line in out.splitlines():
                parts = line.strip().lstrip("+-U").split()
                if len(parts) >= 2:
                    submods[parts[1]] = parts[0][:12]
    except Exception:
        pass
    return sha, submods


def lla_to_ecef(lat_deg, lon_deg, alt_m):
    a = 6378137.0
    e2 = 6.69437999014e-3
    la = math.radians(lat_deg)
    lo = math.radians(lon_deg)
    N = a / math.sqrt(1.0 - e2 * math.sin(la) ** 2)
    return (
        (N + alt_m) * math.cos(la) * math.cos(lo),
        (N + alt_m) * math.cos(la) * math.sin(lo),
        (N * (1.0 - e2) + alt_m) * math.sin(la),
    )


def lla_to_enu(lat_deg, lon_deg, alt_m, ref_lat, ref_lon, ref_alt):
    x1, y1, z1 = lla_to_ecef(lat_deg, lon_deg, alt_m)
    x0, y0, z0 = lla_to_ecef(ref_lat, ref_lon, ref_alt)
    dx, dy, dz = x1 - x0, y1 - y0, z1 - z0
    la = math.radians(ref_lat)
    lo = math.radians(ref_lon)
    e = -math.sin(lo) * dx + math.cos(lo) * dy
    n = -math.sin(la) * math.cos(lo) * dx - math.sin(la) * math.sin(lo) * dy + math.cos(la) * dz
    u = math.cos(la) * math.cos(lo) * dx + math.cos(la) * math.sin(lo) * dy + math.sin(la) * dz
    return e, n, u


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


def read_capture_epoch_unix(iq_path):
    stem = os.path.splitext(iq_path)[0]
    for cand in (stem + ".sigmf-meta", iq_path + ".sigmf-meta"):
        if os.path.isfile(cand):
            try:
                with open(cand, "r", encoding="utf-8") as fp:
                    m = json.load(fp)
                ts = m.get("global", {}).get("gnss_sim:captured_at_unix")
                if ts:
                    return int(ts)
                dt_str = (m.get("captures") or [{}])[0].get("core:datetime")
                if dt_str:
                    dt_obj = datetime.datetime.strptime(dt_str.rstrip("Z").split(".")[0], "%Y-%m-%dT%H:%M:%S")
                    dt_obj = dt_obj.replace(tzinfo=datetime.timezone.utc)
                    return int(dt_obj.timestamp())
            except Exception:
                pass
    return None


def parse_telemetry(stdout_text, stderr_text, native_json_path=None):
    """
    Strictly parse receiver telemetry WITHOUT fabricating missing values:
      - usb_drops starts as None (UNAVAILABLE unless explicitly reported by receiver).
      - Missing height in a fix stays alt=None (never substituted with surveyed truth!).
      - Missing sample epoch stays t=None (never fabricated!).
      - Zero promotion from C/N0 -> frame_sync or frame_sync -> nav_ephem.
    """
    cn0_data = {}
    doppler_data = {}
    pvt_fixes = []
    frame_sync_svs = set()
    nav_ephem_svs = set()
    decoded_subframes = 0
    parity_fail = 0
    usb_drops = None
    pairs_received = None
    pairs_processed = None

    # 1. Structured JSON telemetry (preferred single source of truth when present)
    json_had_fixes = False
    if native_json_path and os.path.isfile(native_json_path):
        try:
            with open(native_json_path, "r", encoding="utf-8") as fp:
                j = json.load(fp)
            if isinstance(j, dict):
                # Transport counters if present in JSON
                tr = j.get("transport") or j.get("rxcap") or {}
                if isinstance(tr, dict):
                    for dk in ("host_dropped_pairs", "dropped_blocks", "usb_drops", "overruns"):
                        if dk in tr and tr[dk] is not None:
                            usb_drops = max(usb_drops or 0, int(tr[dk]))
                    if "received_pairs" in tr and tr["received_pairs"] is not None:
                        pairs_received = int(tr["received_pairs"])
                    if "processed_pairs" in tr and tr["processed_pairs"] is not None:
                        pairs_processed = int(tr["processed_pairs"])

                nav_j = j.get("navigation") or {}
                if isinstance(nav_j, dict):
                    n_sf = int(nav_j.get("subframes_accepted", 0) or 0)
                    decoded_subframes = max(decoded_subframes, n_sf)
                    for ch in (nav_j.get("channels") or []):
                        sv = f"PRN{int(ch.get('prn', 0)):02d}" if "prn" in ch else f"Ch{int(ch.get('k', 0)):+d}"
                        cn0_v = ch.get("mean_cn0_dbhz")
                        if cn0_v is not None and float(cn0_v) > 0.0:
                            cn0_data.setdefault(sv, []).append(float(cn0_v))
                            if ch.get("mean_doppler_hz") is not None:
                                doppler_data.setdefault(sv, []).append(float(ch["mean_doppler_hz"]))
                        if ch.get("bit_synced") or ch.get("nav_synced") or int(ch.get("tm_hits", 0) or 0) > 0:
                            frame_sync_svs.add(sv)
                        if ch.get("eph_valid") or int(ch.get("eph_updates", 0) or 0) > 0:
                            frame_sync_svs.add(sv)
                            nav_ephem_svs.add(sv)

                for sat in (j.get("satellites") or []):
                    prn = int(sat.get("prn", 0) or 0)
                    if prn > 0:
                        sv = f"PRN{prn:02d}"
                        if sat.get("cn0_dbhz") is not None:
                            cn0_data.setdefault(sv, []).append(float(sat["cn0_dbhz"]))
                        if sat.get("doppler_hz") is not None:
                            doppler_data.setdefault(sv, []).append(float(sat["doppler_hz"]))
                        if sat.get("decoded"):
                            frame_sync_svs.add(sv)
                            nav_ephem_svs.add(sv)
                            decoded_subframes = max(decoded_subframes, 1)

                for fix in (j.get("fixes") or j.get("pvt_fixes") or []):
                    lat = fix.get("lat_deg") if "lat_deg" in fix else fix.get("lat")
                    lon = fix.get("lon_deg") if "lon_deg" in fix else fix.get("lon")
                    alt = fix.get("alt_m") if "alt_m" in fix else fix.get("alt")
                    t_val = fix.get("tow_s") if "tow_s" in fix else (fix.get("time_s") if "time_s" in fix else fix.get("tow"))
                    if lat is not None and lon is not None and (abs(float(lat)) > 1e-4 or abs(float(lon)) > 1e-4):
                        pvt_fixes.append({
                            "t": float(t_val) if t_val is not None else None,
                            "lat": float(lat),
                            "lon": float(lon),
                            "alt": float(alt) if alt is not None else None,
                            "nav_source": fix.get("nav_source", "unknown"),
                            "autonomous_eligible": fix.get("autonomous_eligible"),
                        })
                        json_had_fixes = True
        except Exception:
            pass

    # 2. Explicit stdout/stderr parsing (only explicit sync/decode/transport events — NO promotion!)
    for line in (stdout_text + "\n" + stderr_text).splitlines():
        line_s = line.strip()
        if not line_s:
            continue
        line_l = line_s.lower()

        # Explicit transport drop counters
        m_dr = re.search(r"(?:dropped(?:_blocks|\s+blocks|_pairs|\s+pairs)?|host_dropped_pairs|overrun|overflow_count)\s*[:=]\s*(\d+)", line_s, re.I)
        if m_dr:
            val = int(m_dr.group(1))
            usb_drops = val if usb_drops is None else max(usb_drops, val)

        # B1C per-channel summary: PRN metric tracked eph meanC/N0
        m_b1c = re.search(r"(?:^|\s)(\d{1,2})\s+([0-9.]+)\s+yes\s+(YES|NO)\s+([0-9.]+)\s+dB-Hz", line_s, re.I)
        if m_b1c:
            sv = f"PRN{int(m_b1c.group(1)):02d}"
            cn0_data.setdefault(sv, []).append(float(m_b1c.group(4)))
            if m_b1c.group(3).upper() == "YES":
                frame_sync_svs.add(sv)
                nav_ephem_svs.add(sv)
                decoded_subframes += 1

        # Explicit SV token for sync/decode events
        m_sv = re.search(r"\b([GEJCR]\d{1,2}|PRN\s*=?\s*\d{1,2}|Ch\s*[+-]?\d+)\b", line_s, re.I)
        sv_tok = None
        if m_sv:
            raw = re.sub(r"\s+", "", m_sv.group(1)).replace("=", "").upper()
            sv_tok = f"PRN{int(raw[3:]):02d}" if (raw.startswith("PRN") and raw[3:].isdigit()) else raw

        if any(k in line_l for k in ("frame sync", "preamble", "cs25", "meander", "bch ok", "time mark")):
            if "no frame sync" not in line_l and "failed" not in line_l and sv_tok:
                frame_sync_svs.add(sv_tok)
        if any(k in line_l for k in ("frame decoded", "ephemeris decoded", "ephemeris valid", "ephemeris complete", "eph valid", "crc-24q ok", "ldpc pass")):
            decoded_subframes += 1
            if sv_tok:
                frame_sync_svs.add(sv_tok)
                nav_ephem_svs.add(sv_tok)

        if any(k in line_l for k in ("parity fail", "crc fail", "syndrome fail")):
            parity_fail += 1

        # Only parse stdout fixes when JSON had no fixes (avoid double-counting / mixing)
        if not json_had_fixes:
            is_cfg_echo = any(k in line_l for k in ("initial", "anchor", "truth", "reference", "config", "station", "target", "constraint"))
            is_fix_line = any(k in line_l for k in ("broadcast pvt fix", "pos: fix=", "position (lla):"))
            if is_fix_line and not is_cfg_echo:
                m_p = re.search(
                    r"lat(?:itude)?\s*[:=]?\s*([+-]?[0-9]+\.[0-9]+)[\s, deg]*lon(?:gitude)?\s*[:=]?\s*([+-]?[0-9]+\.[0-9]+)(?:.*?(?:alt(?:itude)?|h)\s*[:=]?\s*([+-]?[0-9]+(?:\.[0-9]+)?))?",
                    line_s, re.I
                ) or re.search(
                    r"Position \(LLA\):\s*([+-]?[0-9]+\.[0-9]+)\s*deg,\s*([+-]?[0-9]+\.[0-9]+)\s*deg,\s*([+-]?[0-9]+(?:\.[0-9]+)?)\s*m",
                    line_s, re.I
                )
                if m_p:
                    lat, lon = float(m_p.group(1)), float(m_p.group(2))
                    if lon > 180.0:
                        lon -= 360.0
                    alt = float(m_p.group(3)) if m_p.group(3) is not None else None
                    if -90.0 <= lat <= 90.0 and -180.0 <= lon <= 180.0 and (abs(lat) > 1e-4 or abs(lon) > 1e-4):
                        pvt_fixes.append({"t": None, "lat": lat, "lon": lon, "alt": alt, "nav_source": "unknown", "autonomous_eligible": None})

    return {
        "cn0": cn0_data,
        "doppler": doppler_data,
        "fixes": pvt_fixes,
        "frame_sync_svs": sorted(frame_sync_svs),
        "nav_ephem_svs": sorted(nav_ephem_svs),
        "decoded_subframes": decoded_subframes,
        "parity_fail": parity_fail,
        "usb_drops": usb_drops,
        "pairs_received": pairs_received,
        "pairs_processed": pairs_processed,
    }


def _metric_summary(vals):
    if not vals:
        return {"rms_m": None, "median_m": None, "p95_m": None, "count": 0}
    s = sorted(vals)
    n = len(s)
    rms = round(math.sqrt(sum(v * v for v in s) / n), 2)
    med = round(s[n // 2] if (n % 2 == 1) else 0.5 * (s[n // 2 - 1] + s[n // 2]), 2)
    p95 = round(s[min(n - 1, int(math.floor(0.95 * (n - 1))))], 2)
    return {"rms_m": rms, "median_m": med, "p95_m": p95, "count": n}


def _decimate_1hz(fixes):
    if not fixes:
        return []
    has_t = all(f.get("t") is not None for f in fixes)
    if has_t:
        out = []
        last_bucket = None
        for f in fixes:
            b = int(math.floor(f["t"]))
            if b != last_bucket:
                out.append(f)
                last_bucket = b
        return out
    return list(fixes)


def evaluate_gates(parsed, site_record, max_pos_error_m=1000.0, input_mode="file_replay", receiver_rc=0):
    """
    Strictly evaluate 3 independent gates against ONE predeclared site_record:
      - No min(refA, refB) cherry-picking.
      - Missing usb_drops (None) in native_usb mode -> transport UNAVAILABLE -> Gate 1 FAIL.
      - Non-zero receiver_rc -> overall_pass = False.
      - Missing fix height (alt is None) -> 3D error UNAVAILABLE -> Gate 3 FAIL.
      - Zero navigation promotion: requires explicit frame_sync_svs & nav_ephem_svs & decoded_subframes > 0.
    """
    ref_lat = float(site_record["lat_deg"])
    ref_lon = float(site_record["lon_deg"])
    ref_alt = float(site_record["alt_m"])

    num_tracked = len(parsed["cn0"])
    num_frame_sync = len(parsed["frame_sync_svs"])
    num_nav_ephem = len(parsed["nav_ephem_svs"])
    all_cn0 = [v for vals in parsed["cn0"].values() for v in vals]
    mean_cn0 = round(sum(all_cn0) / len(all_cn0), 2) if all_cn0 else None

    def compute_err_stats(fix_list):
        e2d, e3d, du, enu = [], [], [], []
        missing_alt = 0
        for idx, fix in enumerate(fix_list):
            if fix.get("alt") is None:
                missing_alt += 1
                continue
            e, n, u = lla_to_enu(fix["lat"], fix["lon"], fix["alt"], ref_lat, ref_lon, ref_alt)
            d2 = math.hypot(e, n)
            d3 = math.sqrt(e * e + n * n + u * u)
            e2d.append(d2)
            e3d.append(d3)
            du.append(u)
            enu.append((fix["t"] if fix.get("t") is not None else float(idx), e, n, u, d2, d3))
        return _metric_summary(e2d), _metric_summary(e3d), _metric_summary([abs(x) for x in du]), missing_alt, enu

    s2d_all, s3d_all, sv_all, missing_alt, enu_all = compute_err_stats(parsed["fixes"])
    fixes_1hz = _decimate_1hz(parsed["fixes"])
    s2d_1hz, s3d_1hz, _, _, _ = compute_err_stats(fixes_1hz)

    # Transport gate: in native_usb mode, usb_drops MUST be explicitly reported (not None) and == 0!
    if input_mode == "native_usb":
        transport_ok = (parsed["usb_drops"] is not None and parsed["usb_drops"] == 0)
        transport_status = "PASS" if transport_ok else ("UNAVAILABLE" if parsed["usb_drops"] is None else "FAIL")
    else:
        transport_ok = (parsed["usb_drops"] is None or parsed["usb_drops"] == 0)
        transport_status = "OFFLINE_REPLAY" if parsed["usb_drops"] is None else ("PASS" if parsed["usb_drops"] == 0 else "FAIL")

    gate1_pass = (receiver_rc == 0) and transport_ok and (num_frame_sync >= 3)
    gate2_pass = (receiver_rc == 0) and (num_nav_ephem >= 3) and (parsed["decoded_subframes"] > 0)
    gate3_pass = (
        (receiver_rc == 0)
        and (missing_alt == 0)
        and (s3d_all["rms_m"] is not None)
        and (s3d_all["rms_m"] < max_pos_error_m)
    )

    ttff_s = None
    for fix in parsed["fixes"]:
        if fix.get("t") is not None:
            ttff_s = round(float(fix["t"]), 2)
            break

    return {
        "site_record_id": site_record["site_record_id"],
        "input_mode": input_mode,
        "receiver_returncode": receiver_rc,
        "transport_status": transport_status,
        "num_tracked_svs": num_tracked,
        "mean_cn0_dbhz": mean_cn0,
        "num_frame_sync_svs": num_frame_sync,
        "num_nav_ephem_svs": num_nav_ephem,
        "decoded_subframes": parsed["decoded_subframes"],
        "fixes_total": len(parsed["fixes"]),
        "fixes_missing_alt": missing_alt,
        "ttff_s": ttff_s,
        "err_2d_all": s2d_all,
        "err_3d_all": s3d_all,
        "err_vert_abs_all": sv_all,
        "err_2d_1hz": s2d_1hz,
        "err_3d_1hz": s3d_1hz,
        "enu_series": enu_all,
        "max_pos_error_gate_m": max_pos_error_m,
        "gate1_frame_sync_pass": gate1_pass,
        "gate2_nav_decode_pass": gate2_pass,
        "gate3_pos_accuracy_pass": gate3_pass,
        "overall_pass": bool(gate1_pass and gate2_pass and gate3_pass),
    }


def build_receiver_cmd(input_mode, snapshot_path, fs_hz, duration_s, native_json_path,
                       almanac_file=None, captured_at_unix=None, bias_tee=True, serial=None):
    """
    Build receiver command line for AUTONOMOUS operation.
    CRITICAL P0 RULE: NEVER pass --lat, --lon, --alt, --alt-constraint, or -m (truth) here!
    """
    cmd = [BIN_PATH]
    if input_mode == "native_usb":
        cmd.extend(["-M", "realtime", "-R", "hackrf"])
        if bias_tee:
            cmd.append("--bias-tee")
        if serial and serial != "default":
            cmd.extend(["-U", serial])
        else:
            cmd.extend(["-U", "usb:0"])
    else:
        cmd.extend(["-M", "post-proc", "-f", snapshot_path])

    cmd.extend([FS_FLAG, str(int(fs_hz)), "-F", FMT_ARG, DUR_FLAG, str(int(duration_s)), "-o", native_json_path])
    if almanac_file and os.path.isfile(almanac_file):
        cmd.extend(["--almanac", almanac_file])
    if NEEDS_CAPTURED_AT and captured_at_unix is not None:
        cmd.extend(["--captured-at", str(int(captured_at_unix))])
    if EXTRA_ARGS:
        cmd.extend(EXTRA_ARGS)
    return cmd


def save_outputs(parsed, gates, cfg, plot_paths, csv_path, md_path, json_path, elapsed_s, git_sha, submods, cmd_used):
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
            es = [p[1] for p in enu]
            ns = [p[2] for p in enu]
            ts = [p[0] for p in enu]
            d2s = [p[4] for p in enu]
            d3s = [p[5] for p in enu]
            ax2.scatter(es, ns, s=12, alpha=0.7)
            ax2.scatter([0], [0], color="red", marker="x", s=80, label="Declared ARP")
            ax2.set_title("Horizontal Scatter vs Declared ARP (m)")
            ax2.set_xlabel("East (m)"); ax2.set_ylabel("North (m)"); ax2.legend(fontsize=8)
            ax3.plot(ts, d2s, label="2D Error (m)")
            ax3.plot(ts, d3s, label="3D Error (m)")
            ax3.set_title("2D & 3D Position Error Time Series")
            ax3.legend(fontsize=8)
        else:
            ax2.text(0.5, 0.5, "No Valid 3D Fixes", ha="center", va="center", transform=ax2.transAxes)
            ax3.text(0.5, 0.5, "No Valid 3D Fixes", ha="center", va="center", transform=ax3.transAxes)
        summary_txt = (
            f"Site Record: {gates['site_record_id']}\n"
            f"Input Mode: {gates['input_mode']} (rc={gates['receiver_returncode']})\n"
            f"Transport: {gates['transport_status']} (drops={parsed['usb_drops']})\n"
            f"Frame Sync SVs: {gates['num_frame_sync_svs']} | Nav Eph SVs: {gates['num_nav_ephem_svs']}\n"
            f"2D RMS/Med/P95: {gates['err_2d_all']['rms_m']} / {gates['err_2d_all']['median_m']} / {gates['err_2d_all']['p95_m']} m\n"
            f"3D RMS/Med/P95: {gates['err_3d_all']['rms_m']} / {gates['err_3d_all']['median_m']} / {gates['err_3d_all']['p95_m']} m\n"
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
    receipt = {
        "repo": REPO_DIR_NAME,
        "git_commit": git_sha,
        "submodules": submods,
        "executable_path": BIN_PATH,
        "executable_sha256": sha256_file(BIN_PATH),
        "hil_runner_sha256": sha256_file(os.path.abspath(__file__)),
        "timestamp_utc": now_iso,
        "signal": SIGNAL_NAME,
        "site_record": SITE_RECORD,
        "input_mode": cfg["input_mode"],
        "snapshot_path": cfg.get("snapshot_path"),
        "command": cmd_used,
        "sample_rate_hz": cfg["fs_hz"],
        "center_freq_hz": cfg["fc_hz"],
        "datatype": DEFAULT_DATATYPE,
        "duration_s": cfg["duration_s"],
        "elapsed_s": round(elapsed_s, 2),
        "receiver_returncode": gates["receiver_returncode"],
        "transport_status": gates["transport_status"],
        "usb_drops": parsed["usb_drops"],
        "tracked_svs": svs,
        "mean_cn0_dbhz": gates["mean_cn0_dbhz"],
        "frame_sync_svs": parsed["frame_sync_svs"],
        "nav_ephem_svs": parsed["nav_ephem_svs"],
        "decoded_subframes": parsed["decoded_subframes"],
        "parity_fail": parsed["parity_fail"],
        "fixes_total": gates["fixes_total"],
        "fixes_missing_alt": gates["fixes_missing_alt"],
        "ttff_s": gates["ttff_s"],
        "err_2d_all": gates["err_2d_all"],
        "err_3d_all": gates["err_3d_all"],
        "err_vert_abs_all": gates["err_vert_abs_all"],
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
        fp.write(f"# HackRF One 8.192 MS/s Live HIL Test Report — `{REPO_DIR_NAME}`\n\n")
        fp.write(f"- **Timestamp (UTC)**: `{now_iso}`\n")
        fp.write(f"- **Git Commit**: `{git_sha}` | **Executable SHA-256**: `{(receipt['executable_sha256'] or 'N/A')[:16]}`\n")
        fp.write(f"- **Input Mode**: `{cfg['input_mode']}` (`rc={gates['receiver_returncode']}`, wall `{elapsed_s:.2f} s`)\n")
        fp.write(f"- **Site Record**: `{SITE_RECORD['site_record_id']}` (`{SITE_RECORD['lat_deg']}, {SITE_RECORD['lon_deg']}, {SITE_RECORD['alt_m']} m`, scorer-only)\n")
        fp.write(f"- **Signal**: `{SIGNAL_NAME}` (`Fc={cfg['fc_hz']/1e6:.3f} MHz`, `Fs={cfg['fs_hz']/1e6:.3f} MS/s`, `{DEFAULT_DATATYPE}`)\n\n")
        fp.write("| Metric | Measured Value | Gate |\n| :--- | :--- | :--- |\n")
        fp.write(f"| Transport Status / USB Drops | `{gates['transport_status']}` (`{parsed['usb_drops']}`) | `0` (explicit counter required in native_usb) |\n")
        fp.write(f"| Frame Sync SVs | `{gates['num_frame_sync_svs']}` (`{', '.join(parsed['frame_sync_svs'])}`) | `{'PASS' if gates['gate1_frame_sync_pass'] else 'FAIL'}` |\n")
        fp.write(f"| Decoded Nav Ephemerides | `{gates['num_nav_ephem_svs']}` (`{parsed['decoded_subframes']}` subframes/pages) | `{'PASS' if gates['gate2_nav_decode_pass'] else 'FAIL'}` |\n")
        fp.write(f"| 2D Error (RMS / Med / P95) | `{gates['err_2d_all']['rms_m']} / {gates['err_2d_all']['median_m']} / {gates['err_2d_all']['p95_m']} m` (`N={gates['err_2d_all']['count']}`) | Diagnostic |\n")
        fp.write(f"| 3D Error (RMS / Med / P95) | `{gates['err_3d_all']['rms_m']} / {gates['err_3d_all']['median_m']} / {gates['err_3d_all']['p95_m']} m` | `{'PASS' if gates['gate3_pos_accuracy_pass'] else 'FAIL'}` (`< {gates['max_pos_error_gate_m']} m`) |\n")
        fp.write(f"| 1 Hz Decimated 2D / 3D RMS | `{gates['err_2d_1hz']['rms_m']} m` / `{gates['err_3d_1hz']['rms_m']} m` (`N={gates['err_3d_1hz']['count']}`) | Common cadence |\n")
        fp.write(f"| **Overall Gate** | **`{'PASS' if gates['overall_pass'] else 'FAIL'}`** | **All 3 Criteria** |\n")
    return receipt


def main():
    parser = argparse.ArgumentParser(
        description=f"Phase-1 Hardened HackRF One 8.192 MS/s HIL Runner for {REPO_DIR_NAME} ({SIGNAL_NAME})",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("-M", "--mode", default="realtime", choices=["realtime", "post-proc"],
                        help="realtime = native USB streaming (fails on open error); post-proc = offline snapshot replay")
    parser.add_argument("--use-snapshot", action="store_true", help="Run offline file_replay on snapshot instead of native USB")
    parser.add_argument("--snapshot-path", "--snapshot", dest="snapshot_path", default=DEFAULT_SNAPSHOT)
    parser.add_argument("--duration", type=float, default=DEFAULT_DURATION_S)
    parser.add_argument("--max-pos-error", type=float, default=DEFAULT_MAX_POS_ERROR_M)
    parser.add_argument("--almanac", default=None, help="Optional explicit almanac file (omitted by default for cold autonomous solve)")
    parser.add_argument("--serial", default=None)
    args = parser.parse_args()

    if not os.path.isfile(BIN_PATH):
        print(f"[ERROR] Receiver binary not found: {BIN_PATH}", file=sys.stderr)
        sys.exit(1)

    input_mode = "file_replay" if (args.mode == "post-proc" or args.use_snapshot) else "native_usb"

    if input_mode == "native_usb":
        if not SUPPORTS_NATIVE_HACKRF:
            print(f"[ERROR] {REPO_DIR_NAME} does not yet implement native in-process HackRF capture (pending S4). Refusing silent fallback.", file=sys.stderr)
            sys.exit(2)
        ok, info = check_hackrf_device(args.serial)
        if not ok:
            print(f"[ERROR] Native USB mode requested but HackRF device open check failed: {info} (refusing stale snapshot fallback)", file=sys.stderr)
            sys.exit(2)
        snapshot_path = None
        cap_ts = int(time.time())
    else:
        snapshot_path = args.snapshot_path
        if not os.path.isfile(snapshot_path):
            print(f"[ERROR] Snapshot IQ file not found: {snapshot_path}", file=sys.stderr)
            sys.exit(1)
        cap_ts = read_capture_epoch_unix(snapshot_path)

    native_json = f"/tmp/{REPO_NAME}_native_telemetry.json"
    if os.path.isfile(native_json):
        os.remove(native_json)

    cmd = build_receiver_cmd(
        input_mode=input_mode,
        snapshot_path=snapshot_path,
        fs_hz=DEFAULT_FS_HZ,
        duration_s=args.duration,
        native_json_path=native_json,
        almanac_file=args.almanac,
        captured_at_unix=cap_ts,
        bias_tee=DEFAULT_BIAS_TEE,
        serial=args.serial,
    )
    print(f"[HIL {input_mode.upper()}] {' '.join(cmd)}")
    rc, out, err, elapsed_s = run_cmd(cmd, timeout=max(180, int(args.duration * 6)))

    log_path = os.path.join(REPO_ROOT, "tests", "output", f"{REPO_NAME}_live_run.log")
    os.makedirs(os.path.dirname(log_path), exist_ok=True)
    with open(log_path, "w", encoding="utf-8") as fp:
        fp.write(f"CMD: {' '.join(cmd)}\nRC: {rc}\n")
        fp.write(out)
        if err:
            fp.write("\n--- STDERR ---\n" + err)

    parsed = parse_telemetry(out, err, native_json_path=native_json)
    gates = evaluate_gates(
        parsed,
        site_record=SITE_RECORD,
        max_pos_error_m=args.max_pos_error,
        input_mode=input_mode,
        receiver_rc=rc,
    )
    git_sha, submods = get_git_provenance()
    cfg = {
        "input_mode": input_mode,
        "snapshot_path": snapshot_path,
        "fs_hz": DEFAULT_FS_HZ,
        "fc_hz": DEFAULT_FC_HZ,
        "duration_s": args.duration,
    }
    receipt = save_outputs(
        parsed=parsed,
        gates=gates,
        cfg=cfg,
        plot_paths=[
            os.path.join(REPO_ROOT, "examples", f"{REPO_NAME}_hackrf1_realtime_hil.png"),
            os.path.join(REPO_ROOT, "tests", "output", f"{REPO_NAME}_hackrf1_realtime_hil.png"),
        ],
        csv_path=os.path.join(REPO_ROOT, "tests", "output", f"{REPO_NAME}_telemetry_summary.csv"),
        md_path=os.path.join(REPO_ROOT, "tests", "output", "hackrf1_live_test_report.md"),
        json_path=os.path.join(REPO_ROOT, "examples", f"{REPO_NAME}_hackrf1_realtime_hil_summary.json"),
        elapsed_s=elapsed_s,
        git_sha=git_sha,
        submods=submods,
        cmd_used=cmd,
    )
    print(json.dumps({
        "repo": receipt["repo"],
        "input_mode": receipt["input_mode"],
        "rc": rc,
        "transport": receipt["transport_status"],
        "frame_sync_svs": len(receipt["frame_sync_svs"]),
        "nav_ephem_svs": len(receipt["nav_ephem_svs"]),
        "err_2d_rms_m": receipt["err_2d_all"]["rms_m"],
        "err_3d_rms_m": receipt["err_3d_all"]["rms_m"],
        "overall_pass": receipt["overall_pass"],
    }, indent=2))
    sys.exit(0 if receipt["overall_pass"] else 1)


if __name__ == "__main__":
    main()
