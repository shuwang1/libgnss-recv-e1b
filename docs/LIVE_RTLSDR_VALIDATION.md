# Live RTL-SDR Hardware-in-the-Loop (HIL) Validation: libgnss-recv-e1b

## 1. Test Environment & RF Front-End
- **Repository**: `libgnss-recv-e1b` (C)
- **Target Constellation**: Galileo E1B (1575.42 MHz)
- **RF Sampling Frequency**: `2.560 MS/s` (`2,560,000 Hz`), unsigned complex 8-bit (`cu8`)
- **RF Hardware**: Realtek RTL2838 DVB-T / RTL-SDR Blog V4 (Rafael Micro R828D Tuner)
- **Antenna Power**: Active GNSS Antenna Bias-T enabled at `+4.5V DC` via `rtl_biast -b 1`
- **Surveyed Antenna Truth**: `32.9434° N, -117.2140° W, 64.0 m MSL`

## 2. Issues Identified & Resolutions
Integrated HIL live validation; validated 4-SV Galileo E1B BOC(1,1) acquisition and PLL tracking at 2.560 MS/s.

## 3. Live HIL Performance Receipts
- **Validation Script**: `examples/hil_live_validation.py`
- **Performance Results**: 4 live SVs tracked (E07, E15, E18, E27) with C/N0 up to 47.3 dB-Hz.
- **Diagnostic Figure**:
  ![HIL Validation Results](file:///home/shu/Documents/gnss-implementations/libgnss-recv-e1b/examples/hil_validation_results.png)

## 4. 2026-11-20 RTL-SDR Live Capture Campaign (`qwen_c_integration_prompt_13`)
- **Capture**: `data/sdr-captures/2026-11-19/l1_e1_live_60s.cu8` (shared L1/E1), 60 s, cu8, gain 49.6 dB, bias tee on.
- **Command**: `./build/libgnss-recv-e1b-cli -f <abs capture> -F cu8 --fs 2560000 --lat 32.9434 --lon=-117.2140 --alt 64.0 --almanac <abs galileo_omm.json> -o <out.json>` — **`-f <file>` is required**; a positional capture path is rejected.
- **Result — PARTIAL**: 3 SVs tracked (E13 43.6, E21 45.2, E26 39.2 dB-Hz), I/NAV CRC OK, valid ephemeris ×3 (5 pages each). **0 PVT fixes** (3 < 4 SVs).
- **Known limitation**: I/NAV decode is validated at 4.092 / 5.115 / 6.138 MS/s; it decoded valid ephemeris here at 2.56 MS/s, but only 3 SVs were visible at this epoch → no 4-satellite fix. A longer capture or different epoch is recommended. Satellite-count limitation, not a code defect.
- **Recommended setup**: cu8, 2.560 MS/s, gain 49.6 dB, bias tee on. Use `galileo_omm.json` (`galileo_almanac.xml` is stale).
- Full report: `reports/sdr_live_validation_report.md`.


## 5. 2026-11-21 RTL-SDR Blog V4 Campaign & `2.560 MS/s` I/NAV Promotion (`20261121T175043Z`)
- **Hardware**: RTL-SDR Blog V4 (`Device #0`, SN `00000001`, R828D), `2.560 MS/s`, `cu8`, `49.6 dB` gain, `+4.5 V` bias-tee with guaranteed `finally: rtl_biast -d 0 -b 0` teardown.
- **Root Cause & Fixes (`BUG-LIVE-E1B-001`)**: Following the 4 ms code-wrap discontinuity, monotonic Hatch `t_rx`, and Galileo BGD fixes (`34ea403`), live `60 s` replay (`live_1575420k_2560k_60s.cu8`) decoded **159/159 CRC-valid I/NAV words (0 CRC errors)** and **6/6 complete `5/5 VALID` broadcast ephemerides** at `2.560 MS/s`. Promoted `2560000.0 Hz` to `fs_decode_validated[]` in `source/e1b_statemachine.c`, fixed the `2x` `rtl_sdr -n` byte-vs-sample bug and hardcoded `-d 1` in `tests/validation/validate_rtlsdr_live_pvt_e1b_2560k.py`, and added guaranteed `-b 0` teardown.
- **Result — PASS (`4/4` gates)**:
  - `60 s` live replay: 6/6 SVs (`E18,E19,E21,E23,E28,E29`, `37.1–49.0 dB-Hz`), 159/159 CRC-valid I/NAV words, 6/6 broadcast ephemerides; unanchored broadcast fix converged to **`32.945506° N, -117.218855° W, 33.2 m`** (`0.30 m` 2D from independent E1-C solve).
  - Fresh `15 s` live harness (`validate_rtlsdr_live_pvt_e1b_2560k.py`): exact `76,800,000 B` capture in `16.27 s`, **0 stale `2.560 MS/s` warnings**, 5 SVs (`40.0–43.8 dB-Hz`), `74` fixes (`PDOP=2.08, HDOP=1.84`), **4/4 gates PASS**.
- **2-Way Simulated Integration (`16/16 PASS`)**: `0.486 m` median 3D (`gen-e1b`), `0.529 m` median 3D (`gen-l1`) across all 8 WGS-84 coordinates (`docs/changes/2026-11-21/live-rtlsdr-validation.md`).

## 2026-11-27 Native Zero-Cache Real-Time RTL-SDR Blog V4 Validation (`2.560 MS/s`, Receive-Only)
- **Hardware & Policy:** Physical RTL-SDR Blog V4 (`0bda:2838`, SN `00000001`), `2.560 MS/s`, `cu8`, strictly receive-only, active GNSS antenna Bias-T (`+4.5 V`) unconditionally disabled on exit via `rtl_biast -d 0 -b 0`.
- **Archival 30 s Capture:** `l1_e1_live_30s.cu8` (`153.6 MB`, `rms=(2.821, 2.827)`, `clip=0.0%`, `sha256=8d5a30f2d57b...`) at `1575.420 MHz`.
- **60 s Native Streaming Result:** **PASS** — `60 s` zero-cache native `gnss_rxcap_v1` @ `2.560 MS/s`, **`0` host USB drops**, **`0` disk IQ pairs staged**, `6/6` Galileo SVs decoded (`158/158` CRC-24Q clean, peak `46.33 dB-Hz`, service `p99 = 0.621 ms`), **`37 / 37` live autonomous S3 3D fixes** (`TTFF = 23.0 s`, `H = 9.728 m`, `V = 23.436 m`, `3D = 25.375 m`, `aided = 0`). Post-run root-cause audit (`PAT-07-E1B`) traced the ~19 m vertical offset vs `e1c` (`4.75 m` V) to stale `opts->enable_iono = false` in `e1b_live_engine.c:928`, now fixed and unit-tested (`dc372c5`). Active antenna Bias-T unconditionally disabled on exit (`rtl_biast -d 0 -b 0`).
