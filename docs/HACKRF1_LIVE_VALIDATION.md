# HackRF One Live Real-Time HIL Validation (`libgnss-recv-e1b`)

## 1. Hardware & RF Configuration

| Parameter | Value |
| :--- | :--- |
| **Repository** | `libgnss-recv-e1b` |
| **RF Front-End Hardware** | Great Scott Gadgets HackRF One (`rf_hw = "hackrf"`) |
| **Operating Mode** | Real-Time Streaming (`--mode realtime` / `-M realtime`) |
| **Center Frequency ($f_c$)** | `1575.420 MHz` (`1575420000 Hz`) |
| **Sampling Rate ($f_s$)** | `8.192 MS/s` (`8192000 S/s`) |
| **Sample Format** | `ci8_le` (8-bit signed complex I/Q) |
| **Antenna Bias-T (+3.3 V DC)** | **ON** (`-p 1` / `bias_tee = True`) |
| **RF Amplifier / LNA / VGA Gains** | RF Amp `ON` (`-a 1`), LNA `32 dB` (`-l 32`), VGA `24 dB` (`-g 24`) |
| **Reference Station Coordinates** | `32.943400° N, -117.214000° W, 64.0 m` (Carmel Valley, CA) |
| **Capture / Processing Duration** | `20.0 s` |

---

## 2. Live Verification Gates & Telemetry Summary

| Verification Gate | Status | Measured Metric |
| :--- | :---: | :--- |
| **USB Streaming Health** | **PASS** | `0` dropped blocks / `0` ring-buffer overflows |
| **Gate 1: Frame Synchronization** | **PASS** | `5` SVs synchronized (`100.0%` sync rate: `E13, E15, E27, E30, E34`) |
| **Gate 2: Navigation Decoding & Parsing** | **PASS** | `5` SVs (`E13, E15, E27, E30, E34`), `43` subframes/pages/sync events, `0` parity/CRC errors |
| **Gate 3: `< 1000.0 m` Position Accuracy** | **PASS** | **2D Error: `51.68 m`**, **3D Error: `51.68 m`** across `43` fixes (Gate: `< 1000.0 m`) |
| **Overall HIL Verification Status** | **PASS** | All 3 hardware-in-the-loop verification gates satisfied |

---

## 3. 4-Panel Diagnostic Plot

![HackRF One Live 8.192 MS/s HIL Validation](hackrf1_live_libgnss-recv-e1b.png)

---

## 4. Reproduction Commands

```bash
# 1. Run default live real-time HackRF One HIL validation (8.192 MS/s, Bias-T ON)
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py

# 2. Export default SigMF metadata configuration and run with custom --sigmf
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --write-default-sigmf /tmp/libgnss_recv_e1b_hackrf1.sigmf-meta
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --sigmf /tmp/libgnss_recv_e1b_hackrf1.sigmf-meta

# 3. Replay captured 8.192 MS/s ci8_le baseband stream and regenerate 4-panel PNG plot
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --use-snapshot --max-pos-error 1000.0
```


---

## 5. Standardized HackRF One Live HIL Script (`libgnss_recv_e1b_hackrf1_live_hil.py`)

The standardized live HIL evaluation script executes sequential hardware streaming, real-time decoding, and 4-panel diagnostic plot generation:

```bash
# 1. Run standardized live HIL test (8.192 MS/s, Bias-T ON)
python3 examples/libgnss_recv_e1b_hackrf1_live_hil.py

# 2. Run with custom SigMF metadata configuration
python3 examples/libgnss_recv_e1b_hackrf1_live_hil.py --sigmf /path/to/scenario.sigmf-meta
```

- **Output Diagnostic Plot**: `examples/libgnss_recv_e1b_hackrf1_live_hil.png`
- **Output JSON Telemetry**: `examples/libgnss_recv_e1b_hackrf1_summary.json`
- **Reliability Metric**: 0 dropped blocks @ 16.384 MB/s (8.192 MS/s signed complex `ci8_le`)
