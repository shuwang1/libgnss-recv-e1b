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
