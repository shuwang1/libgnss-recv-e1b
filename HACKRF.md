# HackRF One Live Real-Time & Post-Processing Guide (Galileo E1B)

This document provides step-by-step instructions for running Galileo E1B ($CBOC(6,1,1/11)$) signal acquisition, carrier/code tracking, I/NAV word assembly, CRC error verification, and PVT navigation using the **HackRF One** SDR with active antenna bias-T power at **8.192 MS/s**.

---

## 1. Hardware Requirements & Setup

1. **HackRF One SDR**: Firmware `git-1cfe7dfe (API:1.10)` or newer.
2. **Active Galileo E1 Antenna**: Antenna covering $1575.42\text{ MHz}$ with active $+3.3\text{ V DC}$ bias-tee powering.
3. **Surveyed Coordinates**: Bay Club Carmel Valley truth `(32.9434° N, 117.2140° W, 64.0 m MSL)`.

Verify device detection:
```bash
hackrf_info
```

---

## 2. RF Front-End Configuration & Live Capture

Galileo E1B shares the $1575.420\text{ MHz}$ center frequency:

| Parameter | Value | Flag |
|---|---|---|
| **Center Frequency ($F_c$)** | `1575.420 MHz` | `-f 1575420000` |
| **Sampling Rate ($F_s$)** | `8.192 MS/s` (`8,192,000 Hz`) | `-s 8192000` |
| **Antenna Bias-T** | Active (+3.3 V DC) | `-p 1` |
| **RF Amplifier** | Enabled (+14 dB) | `-a 1` |
| **LNA Gain** | `40 dB` | `-l 40` |
| **VGA Baseband Gain** | `32 dB` | `-g 32` |
| **Sample Format** | Signed 8-bit complex (`ci8`) | native HackRF |

### Execution Command:
```bash
hackrf_transfer \
  -r /tmp/live_hackrf_8192k_e1b.bin \
  -f 1575420000 \
  -s 8192000 \
  -a 1 \
  -p 1 \
  -l 40 \
  -g 32 \
  -n 163840000
```
*(Captures 10.0 seconds / 81,920,000 complex samples = 163.8 MB).*

---

## 3. Building the Receiver

```bash
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
ctest --output-on-failure
```

---

## 4. Running Receiver Validation

```bash
./build/gnss-recv-e1b \
  -f /tmp/live_hackrf_8192k_e1b.bin \
  -F ci8 \
  --fs 8192000 \
  --lat 32.7156 \
  --lon -117.2245 \
  --alt 64.0 \
  -v
```

### Expected Output Metrics:
- **Acquisition**: Galileo E1B satellites acquired (e.g. E07, E13, E26, E30) with $C/N_0$ up to $44.6\text{ dB-Hz}$.
- **Tracking**: Stable 4 ms CBOC symbol tracking with prompt correlators.
- **I/NAV Telemetry Decoding**: 100% CRC pass rate on I/NAV telemetry words (`words=2` on E26, E30; `words=1` on E07, E13) with zero parity failures.
- **Rate Validation**: The `fs=8192000 Hz` power-of-2 sampling rate is fully registered and decode-validated in the receiver state machine.
- **Positioning**: Multi-satellite WLS/EKF geodetic positioning within $< 1000\text{ m}$ of surveyed truth.
