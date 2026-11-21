# Live RTL-SDR Blog V4 (`2.560 MS/s`) Validation & I/NAV Rate Promotion (`2026-11-21`)

## Summary
- **Run ID**: `20261121T175043Z`
- **Hardware**: RTL-SDR Blog V4 (`Device #0`, SN `00000001`, R828D, `49.6 dB` gain, `+4.5 V` bias-tee with guaranteed `rtl_biast -d 0 -b 0` teardown)
- **Root Cause (`BUG-LIVE-E1B-001` & Harness Defects)**:
  - After the `PROMPT-3B` code-wrap discontinuity fix (`34ea403`), live over-the-air RTL-SDR `2.560 MS/s` testing (`60 s`, `live_1575420k_2560k_60s.cu8`) decoded **159/159 CRC-valid I/NAV words (0 CRC errors)** and **6/6 complete `5/5 VALID` broadcast ephemerides**, rendering the legacy `fs_decode_failed[]` warning for `2560000.0 Hz` in `source/e1b_statemachine.c` stale.
  - `tests/validation/validate_rtlsdr_live_pvt_e1b_2560k.py` passed `num_bytes` instead of complex sample count to `rtl_sdr -n` (capturing 2× duration / `153.6 MB` instead of `76.8 MB`), hardcoded device index `-d 1`, stored captures in `/tmp/` (16 GiB tmpfs), and lacked guaranteed `finally:` bias-tee teardown.
- **Fixes Applied**:
  - `source/e1b_statemachine.c` & `tests/unit/test_receiver.c`: Promoted `2560000.0 Hz` from `fs_decode_failed[]` to `fs_decode_validated[]` and updated unit test expectations.
  - `tests/validation/validate_rtlsdr_live_pvt_e1b_2560k.py`: Fixed `rtl_sdr -n` to pass `num_samples` (`38,400,000` for `15 s`), switched to dynamic Blog V4 device discovery, moved captures to `~/.cache/gnss-live-captures/`, added guaranteed `finally: rtl_biast -d <idx> -b 0`, updated `--alt` to EGM2008 `29.93 m`, and passed `-F cu8`.
  - `docs/live_rtlsdr_pvt_validation_e1b_2560k.png`: Regenerated from live RTL-SDR Blog V4 run.

## Verification Evidence
1. **Release CTest**: `test_receiver`, `test_tracking_kh_dll`, `synthtest`, `e2etest` — **PASS**.
2. **TSan + UBSan (`setarch x86_64 -R`)**: `test_receiver` + `test_tracking_kh_dll` — **2/2 PASS** (0 data races).
3. **60 s Live Replay (`live_1575420k_2560k_60s.cu8`)**: 6/6 Galileo SVs (`E18,E19,E21,E23,E28,E29`, `37.1–49.0 dB-Hz`), **159/159 CRC-valid I/NAV words**, **6/6 full broadcast ephemerides**, unanchored broadcast fix at `32.945506° N, -117.218855° W, 33.2 m` (`0.30 m` 2D from independent E1-C solve).
4. **Fresh Live RTL-SDR Hardware Run (`15 s`)**: `validate_rtlsdr_live_pvt_e1b_2560k.py` — exact `76,800,000 B` capture in `16.27 s`, **0 `2.560 MS/s` warnings**, 5 SVs (`E19,E21,E23,E28,E29`, `40.0–43.8 dB-Hz`), `74` fixes (`PDOP=2.08, HDOP=1.84`), **4/4 gates PASS**, `rtl_biast -d 0 -b 0` confirmed.
