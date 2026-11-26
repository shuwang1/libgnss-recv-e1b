# HackRF One 8.192 MS/s Live HIL Test Report — `libgnss-recv-e1b`

- **Timestamp (UTC)**: `2026-11-26T06:04:51Z`
- **Git Commit**: `d984ef4`
- **Signal**: `Galileo E1-B (1575.42 MHz, I/NAV)` (`Fc = 1575.420 MHz`, `Fs = 8.192 MS/s`, `ci8_le`, Bias-T `ON`)
- **Positioning Engine**: `internal` (Native Internal WLS/EKF)
- **Almanac**: `/home/shu/.cache/gnss/almanac/current_galileo.xml`
- **RINEX**: `/home/shu/.cache/gnss/rinex/BRDC00WRD_S_20263300000_01D_MN.rnx`
- **Processing Runtime**: `42.39 s`

## Gate Summary

| Metric | Measured Value | Gate |
| :--- | :--- | :--- |
| USB / Ring Drops | `0` | `0` |
| SVs Tracked (Mean C/N0) | `4` (`40.66 dB-Hz`) | `>= 3` |
| Frame / Secondary Sync SVs | `4` (`E21, E23, E26, E33`) | `PASS` |
| Nav Ephemerides Decoded | `4` (`70` subframes/pages) | `PASS` |
| Internal PVT Fixes | `174` | `>= 1` |
| 2D / 3D RMS Error (Surveyed Campus `32.9434, -117.2140`) | `509.8 m` / `509.81 m` | `PASS` (`< 1000 m`) |
| 2D / 3D RMS Error (Nominal Campus `32.9500, -117.2200`) | `916.75 m` / `916.87 m` | Diagnostic |
| 2D / 3D RMS Error (Spec Prompt `32.7156, -117.2245`) | `25289.29 m` / `25289.38 m` | 26 km offset check |
| **Overall Gate** | **`PASS`** | **All 3 Criteria** |
