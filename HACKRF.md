# HackRF One Live Real-Time & Post-Processing Guide (Galileo E1B)

This document provides step-by-step instructions for running Galileo E1B ($CBOC(6,1,1/11)$) signal acquisition, carrier/code tracking, I/NAV word assembly, CRC error verification, and PVT navigation using the **HackRF One** SDR with active antenna bias-T power at **8.192 MS/s**.

---

## 1. Hardware Requirements & Setup

1. **HackRF One SDR**: Firmware `git-1cfe7dfe (API:1.10)` or newer.
2. **Active Galileo E1 Antenna**: Antenna covering $1575.42\text{ MHz}$ with active $+3.3\text{ V DC}$ bias-tee powering.
3. **Surveyed Ground Truth**: Carmel Valley antenna reference site:
   - Latitude: `32.9434° N`
   - Longitude: `-117.2140° W`
   - Ellipsoidal Altitude: `64.0 m` MSL

Verify SDR hardware detection:
```bash
hackrf_info
```

---

## 2. RF Front-End Configuration & Live Capture

Galileo E1B shares the $1575.420\text{ MHz}$ center frequency:

| Parameter | Value | Flag | Description |
|---|---|---|---|
| **Center Frequency ($F_c$)** | `1575.420 MHz` | `-f 1575420000` | Galileo E1 carrier frequency |
| **Sampling Rate ($F_s$)** | `8.192 MS/s` (`8,192,000 Hz`) | `-s 8192000` | $32768\text{ samples}$ per 4 ms primary code period |
| **Antenna Bias-T** | Enabled (+3.3 V DC) | `-p 1` | Powers active antenna LNA |
| **RF Amplifier** | Enabled (+14 dB) | `-a 1` | Front-end preamplifier |
| **LNA Gain** | `40 dB` | `-l 40` | Low Noise Amplifier intermediate gain |
| **VGA Baseband Gain** | `32 dB` | `-g 32` | Variable Gain Amplifier baseband gain |
| **Sample Format** | Signed 8-bit complex (`ci8`) | native HackRF | Interleaved $I_0, Q_0, I_1, Q_1, \dots$ |

### Capture Command:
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

## 4. Running the Receiver

`libgnss-recv-e1b` provides `libgnss-recv-e1b-cli` supporting unified dual execution modes:

### Mode A: Post-Processing (`-M post-proc`)
Process pre-recorded HackRF IQ baseband recordings with ground truth verification:

```bash
./build/libgnss-recv-e1b-cli \
  -M post-proc \
  -f /tmp/live_hackrf_8192k_e1b.bin \
  -F ci8 \
  --fs 8192000 \
  -m "32.9434,-117.2140,64.0" \
  --max-pos-error 100.0 \
  -v
```

### Mode B: Real-Time Concurrent Pipeline (`-M realtime`)
Stream live baseband IQ through the concurrent multithreaded architecture with a lock-free `drop-oldest` ring buffer:

```bash
./build/libgnss-recv-e1b-cli \
  -M realtime \
  -R hackrf \
  -U usb:0 \
  -m "32.9434,-117.2140,64.0" \
  --overflow drop-oldest \
  --max-pos-error 100.0 \
  -v
```

### Key CLI Parameters:
| Flag | Long Option | Description |
|---|---|---|
| `-M <mode>` | `--mode <mode>` | Operating mode: `post-proc` (default) or `realtime` |
| `-R <model>` | `--rf-hw <model>` | Front-end profile: `hackrf`, `rtlsdr`, `bladerf`, `plutosdr`, `usrp` |
| `-U <port>` | `--usb <port>` | USB device specifier (`bus:dev`, index, or serial) |
| `-f <path>` | `--file <path>` | Input IQ baseband file path (in `post-proc` mode) |
| `-F <fmt>` | `--format <fmt>` | Baseband sample format: `ci8`, `cu8`, `ci16`, `cf32` |
| `--fs <hz>` | `--fs <hz>` | Sampling rate in Hz (e.g. `8192000` or `8.192M`) |
| `-m <truth>` | `--truth <truth>` | Ground truth position `lat,lon,alt` for accuracy gating |
| `--overflow <p>` | `--overflow <p>` | Overflow policy: `drop-oldest` (default), `block`, `drop-newest` |
| `--max-pos-error <m>` | `--max-pos-error` | Maximum allowable 3D position error in meters (default `100.0`) |
| `-o <path>` | `--json <path>` | Export structured JSON fixes and metrics (`-` for stdout) |

---

## 5. Real-Time Architecture & 4 ms Symbol Coasting

In `-M realtime` mode:
1. **Lock-Free Ring Buffer**: USB/IP ingestion writes incoming sample blocks to a circular ring buffer tagged with monotonic `sample_index`.
2. **Drop-Oldest Backpressure**: When soft Viterbi or WLS solving incurs temporary delays, older unread slabs are dropped cleanly.
3. **NCO Coasting Across Drops**: Across a dropped gap of $\Delta N$ samples:
   - Carrier phase: $\phi_{\text{carr}} \leftarrow (\phi_{\text{carr}} + \Delta N \cdot f_{\text{carr}} / F_s) \pmod{1.0}$
   - 4092-chip code phase: $\phi_{\text{code}} \leftarrow (\phi_{\text{code}} + \Delta N \cdot f_{\text{code}} / F_s) \pmod{4092.0}$
   - 4 ms symbol epoch: advances by $\lfloor \Delta N / N_{4\text{ms}} \rfloor \pmod{250}$, maintaining I/NAV page-part synchronization.

---

## 6. Expected Performance & Verification Gates

- **Acquisition**: Galileo E1B satellites acquired (e.g. E07, E13, E26, E30) with $C/N_0$ up to $44.6\text{ dB-Hz}$.
- **Tracking**: Stable 4 ms CBOC symbol tracking with prompt correlators.
- **I/NAV Telemetry Decoding**: 100% CRC pass rate on I/NAV telemetry words (`words=2` on E26, E30; `words=1` on E07, E13) with zero parity failures.
- **PVT Accuracy Gate**: Overdetermined WLS geodetic positioning within $< 100.0\text{ m}$ of surveyed ground truth.
