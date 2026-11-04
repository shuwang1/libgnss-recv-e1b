# Using `libgnss-recv-e1b` with a Separate RTKLIB / RTKNAVI SPP or RTK Positioning Engine

This manual provides step-by-step instructions for using **`libgnss-recv-e1b`** (C99/C11 **Galileo E1-B I/NAV CBOC(6,1,1/11) (1575.42 MHz)** software-defined radio receiver) with a separate **RTKLIB** or **RTKNAVI** instance as either a **Single Point Positioning (SPP)** or **Carrier-Phase Real-Time Kinematic (RTK)** positioning engine.

---

## Table of Contents

1. [Architecture & Observation Extrapolation](#1-architecture--observation-extrapolation)
2. [Building `libgnss-recv-e1b`](#2-building-repo_name)
3. [CLI Flags for RTKLIB / RINEX / RTCM3 Integration](#3-cli-flags-for-rtklib--rinex--rtcm3-integration)
4. [Real-Time SPP & RTK with Separate `RTKNAVI` (GUI) or `rtkrcv` (CLI) via TCP](#4-real-time-spp--rtk-with-separate-rtknavi-gui-or-rtkrcv-cli-via-tcp)
   - [4.1 Step 1: Launch `libgnss-recv-e1b` as an RTCM v3.3 TCP Server](#41-step-1-launch-repo_name-as-an-rtcm-v33-tcp-server)
   - [4.2 Mode A: Separate `RTKNAVI` / `rtkrcv` as a Single Point Positioning (SPP) Engine](#42-mode-a-separate-rtknavi--rtkrcv-as-a-single-point-positioning-spp-engine)
   - [4.3 Mode B: Separate `RTKNAVI` / `rtkrcv` as a Carrier-Phase Differential RTK Engine](#43-mode-b-separate-rtknavi--rtkrcv-as-a-carrier-phase-differential-rtk-engine)
   - [4.4 Dual-SDR Base + Rover RTK Setup](#44-dual-sdr-base--rover-rtk-setup)
5. [Offline Post-Processed SPP & RTK with Separate `rnx2rtkp` (CLI) or `RTKPOST` (GUI)](#5-offline-post-processed-spp--rtk-with-separate-rnx2rtkp-cli-or-rtkpost-gui)
   - [5.1 Step 1: Export RINEX v3.04 / v4.00 Observation & Navigation Files](#51-step-1-export-rinex-v304--v400-observation--navigation-files)
   - [5.2 Mode A: Post-Processed SPP with `rnx2rtkp` / `RTKPOST`](#52-mode-a-post-processed-spp-with-rnx2rtkp--rtkpost)
   - [5.3 Mode B: Post-Processed Kinematic & Static RTK with `rnx2rtkp` / `RTKPOST`](#53-mode-b-post-processed-kinematic--static-rtk-with-rnx2rtkp--rtkpost)
6. [In-Process Embedded RTKLIB Mode (`--rtklib-mode spp` / `rtk`)](#6-in-process-embedded-rtklib-mode---rtklib-mode-spp--rtk)
7. [Troubleshooting & Best Practices](#7-troubleshooting--best-practices)

---

## 1. Architecture & Observation Extrapolation

`libgnss-recv-e1b` integrates the **`gnss_rtklib_bridge`** engine (`gnss_rtklib_bridge.h`), which extrapolates asynchronous per-channel tracking correlation dumps ($k_{\text{dump}}$) to a **common receiver observation epoch** ($k_{\text{rx}}$) at `--obs-rate` Hz (`gnss_rtk_extrapolate_obs()`), maintaining strict carrier-code phase-rate coherence ($|\lambda \Delta L - \Delta P| = 0$) required for RTK integer ambiguity resolution (`SOLQ_FIX`).

```
+-------------------------------------------------------------------------+
| libgnss-recv-e1b                                                        |
|                                                                         |
|  RF Baseband (File / RTL-SDR / HackRF / USRP / BladeRF / PlutoSDR)      |
|       |                                                                 |
|       v                                                                 |
|  Acquisition & Tracking Loops (PLL / DLL / FLL) + Telemetry Demodulator |
|       |                                                                 |
|       v                                                                 |
|  Common-Epoch Extrapolator (gnss_rtk_extrapolate_obs @ --obs-rate Hz)   |
|       |                                                                 |
|       +---> [Real-Time TCP Server] RTCM v3.3 MSM7 + Broadcast Ephemeris |
|       |          |                                                      |
|       |          +---> Separate RTKNAVI (GUI) / rtkrcv (CLI) [SPP / RTK]|
|       |                                                                 |
|       +---> [RINEX v3.04 / v4.00 Files] rover.obs + rover.nav           |
|       |          |                                                      |
|       |          +---> Separate rnx2rtkp (CLI) / RTKPOST (GUI) [SPP/RTK]|
|       |                                                                 |
|       +---> [Embedded Solver] In-process RTKLIB pntpos() / rtkpos()     |
+-------------------------------------------------------------------------+
```

### Signal & Observation Mapping (Galileo E1-B I/NAV CBOC(6,1,1/11) (1575.42 MHz))

| Property | Value |
| :--- | :--- |
| **Constellation** | Galileo (RINEX System `E`) |
| **RINEX v3.04 / v4.00 Observation Codes** | `C1B` (Pseudorange, m), `L1B` (Carrier Phase, cycles), `D1B` (Doppler, Hz), `S1B` (C/N0, dB-Hz) |
| **RINEX v4.00 Navigation Record Tag** | `> EPH Exx INAV` |
| **RTCM v3.3 Observation Messages** | `1094 (Galileo MSM4)` or `1097 (Galileo MSM7)` |
| **RTCM v3.3 Ephemeris Message** | `1046 (Galileo I/NAV Broadcast Ephemeris)` |
| **Loss-of-Lock Indicator (LLI)** | Bit 0 (`0x01`): Carrier cycle slip / lock loss; Bit 1 (`0x02`): Unresolved half-cycle ($180^\circ$) Costas phase ambiguity |

> [!IMPORTANT]
> **Ephemeris Decoding Latency**: Galileo I/NAV nominal subframes are 30 seconds long (15 pages × 2 seconds/page, Words 1–4 carrying ephemeris and clock).

---

## 2. Building `libgnss-recv-e1b`

```bash
cmake -S . -B build && cmake --build build -j$(nproc)
```

---

## 3. CLI Flags for RTKLIB / RINEX / RTCM3 Integration

| CLI Option | Values / Format | Default | Description |
| :--- | :--- | :--- | :--- |
| `--obs-out-fmt <fmt>` | `none`, `rinex3`, `rinex4`, `rtcm3`, `both` | `none` | Select observation & navigation output format |
| `--rinex-obs <path>` | `<file>.obs` | `""` | Output RINEX v3.04 or v4.00 observation file path |
| `--rinex-nav <path>` | `<file>.nav` | `""` | Output RINEX v3.04 or v4.00 broadcast navigation file path |
| `--rtcm-out <uri>` | `<file>.rtcm3`, `tcp://0.0.0.0:9999`, or `:9999` | `""` | Output RTCM v3.3 file path or non-blocking TCP server bind URI |
| `--rtcm-msm <4\|7>` | `4` (MSM4) or `7` (MSM7) | `7` | RTCM v3.3 Multiple Signal Message precision level (`7` = high-precision for RTK) |
| `--rtklib-mode <mode>` | `none`, `spp`, `rtk`, `external` | `none` | `none`: native receiver WLS/EKF; `spp`: embedded RTKLIB `pntpos()`; `rtk`: embedded `rtkpos()`; `external`: stream to separate `RTKNAVI`/`rtkrcv` |
| `--rtk-base <uri>` | `<base>.rtcm3` or `tcp://host:port` | `""` | Base station RTCM v3.3 input stream/file for embedded differential RTK mode |
| `--obs-rate <Hz>` | `1.0` .. `20.0` | `10.0` | Common-reception-time observation measurement rate in Hz |
| `-E, --elevation <deg>` | `0.0` .. `90.0` | `10.0` | Minimum satellite elevation mask angle in degrees |

---

## 4. Real-Time SPP & RTK with Separate `RTKNAVI` (GUI) or `rtkrcv` (CLI) via TCP

### 4.1 Step 1: Launch `libgnss-recv-e1b` as an RTCM v3.3 TCP Server

 `libgnss-recv-e1b` hosts a built-in non-blocking TCP server that streams RTCM v3.3 High-Precision MSM7 (`1097 (Galileo MSM7)`) observations at `--obs-rate` Hz and broadcast ephemerides (`1046 (Galileo I/NAV Broadcast Ephemeris)`) as soon as each satellite's navigation frame is decoded.

#### From a Recorded Baseband File:
```bash
./build/libgnss-recv-e1b-cli \
  -f /path/to/capture.bin \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9999 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10
```

#### From Live SDR Hardware (e.g., RTL-SDR Blog V4 or HackRF One):
```bash
# Live RTL-SDR Blog V4 @ 2.560 MS/s with active Bias-T
./build/libgnss-recv-e1b-cli \
  -M realtime \
  -U 0 \
  -R rtlsdr \
  --bias-tee \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9999 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10
```

---

### 4.2 Mode A: Separate `RTKNAVI` / `rtkrcv` as a Single Point Positioning (SPP) Engine

Use this mode when operating a single rover receiver without a differential base station.

#### Option 1: Using **RTKNAVI** (GUI) for SPP
1. Launch **RTKNAVI** (`rtknavi` or `rtknavi_qt`).
2. Click **`I` (Input Streams)**:
   - Enable **`(1) Rover`** $\to$ **Type**: `TCP Client`, **Format**: `RTCM 3`.
   - Click **`...` (Opt)** next to Rover and set **Server Address** = `127.0.0.1`, **Port** = `9999`.
   - Leave **`(2) Base Station`** and **`(3) Correction`** unchecked.
3. Click **`Options...`**:
   - **`Setting1` Tab**:
     - **Positioning Mode**: `Single`
     - **Frequencies**: `L1`
     - **Elevation Mask**: `10` deg
     - **Ionosphere Correction**: `Broadcast`
     - **Troposphere Correction**: `Saastamoinen`
     - **Navigation System**: Check **Galileo** (`E`).
4. Click **`Start`**. Once at least 4 satellites decode their broadcast ephemerides (`1046 (Galileo I/NAV Broadcast Ephemeris)`), the status indicator turns **`SINGLE`** (`Q=5`) and displays real-time geodetic coordinates, velocity, and DOP.

#### Option 2: Using **`rtkrcv`** (CLI) for SPP
Save the following configuration as `rtkrcv_spp_e1b.conf`:

```ini
# rtkrcv_spp_e1b.conf — Standalone Single Point Positioning (SPP)
console-passwd     = admin
console-timetype   = gpst
console-soltype    = deg

# Rover Input Stream (from libgnss-recv-e1b)
inpstr1-type       = tcpcli
inpstr1-path       = 127.0.0.1:9999
inpstr1-format     = rtcm3
inpstr2-type       = off

# Solution Output Stream
outstr1-type       = file
outstr1-path       = spp_e1b.pos
outstr1-format     = llh

# SPP Positioning Configuration
pos1-posmode       = single       # Single Point Positioning (pntpos)
pos1-frequency     = l1
pos1-soltype       = forward
pos1-elmask        = 10.0
pos1-ionoopt       = brdc
pos1-tropopt       = saas
pos1-sateph        = brdc
pos1-navsys        = 8            # (8:gal)

out-solformat      = llh
out-outhead        = on
out-degform        = deg
```

Run `rtkrcv`:
```bash
rtkrcv -s -o rtkrcv_spp_e1b.conf
```

---

### 4.3 Mode B: Separate `RTKNAVI` / `rtkrcv` as a Carrier-Phase Differential RTK Engine

Use this mode to achieve centimeter-level (`SOLQ_FIX`, `Q=1`) or decimeter-level (`SOLQ_FLOAT`, `Q=2`) carrier-phase differential positioning against a Base Station (NTRIP caster, CORS station, commercial reference receiver, or a second SDR instance).

#### Option 1: Using **RTKNAVI** (GUI) for Kinematic / Static RTK
1. Launch **RTKNAVI** and click **`I` (Input Streams)**:
   - Enable **`(1) Rover`**:
     - **Type**: `TCP Client` (`127.0.0.1:9999`), **Format**: `RTCM 3`.
   - Enable **`(2) Base Station`**:
     - **Type**: `NTRIP Client` (e.g., local CORS / RTK2go) **or** `TCP Client` (e.g., `127.0.0.1:9998`).
     - **Format**: `RTCM 3`.
2. Click **`Options...`**:
   - **`Setting1` Tab**:
     - **Positioning Mode**: `Kinematic` (moving rover) or `Static` (stationary rover).
     - **Frequencies**: `L1`
     - **Elevation Mask**: `15` deg
     - **Navigation System**: Check **Galileo** (`E`).
   - **`Setting2` Tab**:
     - **Integer Ambiguity Resolution (GPS/GAL/BDS)**: `Continuous` or `Fix and Hold`
     - **GLONASS Ambiguity Resolution**: `off`
     - **Min Ratio to Fix Ambiguity**: `3.0`
   - **`Positions` Tab**:
     - Under **Base Station**, select **`RTCM Antenna Position`** (if the base stream broadcasts RTCM `1005`/`1006`) or enter the surveyed Base Station **`Lat/Lon/Height`** (deg, m) / **`ECEF-X/Y/Z`** (m) manually.
3. Click **`Start`**.
   - As double-differenced carrier-phase residuals converge and half-cycle ambiguities resolve (`LLI` bit 1 clears to `0`), `RTKNAVI` transitions from **`SINGLE`** (`Q=5`) $\to$ **`FLOAT`** (`Q=2`) $\to$ **`FIX`** (`Q=1`).

#### Option 2: Using **`rtkrcv`** (CLI) for Kinematic / Static RTK
Save the following configuration as `rtkrcv_rtk_e1b.conf`:

```ini
# rtkrcv_rtk_e1b.conf — Carrier-Phase Differential RTK Positioning (rtkpos)
console-passwd     = admin
console-timetype   = gpst
console-soltype    = deg

# Input Stream 1: Rover RTCM3 stream from libgnss-recv-e1b
inpstr1-type       = tcpcli
inpstr1-path       = 127.0.0.1:9999
inpstr1-format     = rtcm3

# Input Stream 2: Base Station RTCM3 stream (TCP or NTRIP: user:pass@caster:port/mount)
inpstr2-type       = tcpcli
inpstr2-path       = 127.0.0.1:9998
inpstr2-format     = rtcm3

# Solution Output Stream
outstr1-type       = file
outstr1-path       = rtk_e1b.pos
outstr1-format     = llh

# RTK Positioning Options
pos1-posmode       = kinematic    # (kinematic, static, or movingbase)
pos1-frequency     = l1
pos1-soltype       = forward
pos1-elmask        = 15.0
pos1-ionoopt       = brdc
pos1-tropopt       = saas
pos1-sateph        = brdc
pos1-navsys        = 8            # (8:gal)

# Carrier-Phase Ambiguity Resolution (LAMBDA)
pos2-armode        = fix-and-hold # (off, continuous, instantaneous, fix-and-hold)
pos2-gloarmode     = off          # (off, on, autocal)
pos2-bdsarmode     = on
pos2-arthres       = 3.0          # LAMBDA ratio-test threshold
pos2-arlockcnt     = 5            # Min lock count before ambiguity fix
pos2-arelmask      = 15.0         # Min elevation (deg) for ambiguity resolution
pos2-slipthres     = 0.05         # Cycle-slip threshold (m)
pos2-maxage        = 30.0         # Max age of differential corrections (s)

# Base Station Antenna Position (use "rtcm" if stream includes 1005/1006, or "llh")
ant2-postype       = llh          # (llh, xyz, rtcm)
ant2-pos1          = 34.00000000  # Base Station Latitude (deg)
ant2-pos2          = 108.00000000 # Base Station Longitude (deg)
ant2-pos3          = 450.000      # Base Station Ellipsoidal Height (m)

out-solformat      = llh
out-outhead        = on
out-degform        = deg
```

Run `rtkrcv`:
```bash
rtkrcv -s -o rtkrcv_rtk_e1b.conf
```

---

### 4.4 Dual-SDR Base + Rover RTK Setup

You can run two instances of `libgnss-recv-e1b` — one acting as the **Base Station** on TCP port `9998` and one acting as the **Rover** on TCP port `9999` — and feed both into `RTKNAVI` or `rtkrcv`:

```bash
# Terminal 1: Base Station SDR receiver on port 9998
./build/libgnss-recv-e1b-cli \
  -f /path/to/base_capture.bin \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9998 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10

# Terminal 2: Rover SDR receiver on port 9999
./build/libgnss-recv-e1b-cli \
  -f /path/to/rover_capture.bin \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9999 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10

# Terminal 3: External RTKLIB rtkrcv engine solving Base + Rover RTK
rtkrcv -s -o rtkrcv_rtk_e1b.conf
```

---

## 5. Offline Post-Processed SPP & RTK with Separate `rnx2rtkp` (CLI) or `RTKPOST` (GUI)

### 5.1 Step 1: Export RINEX v3.04 / v4.00 Observation & Navigation Files

```bash
# Generate Rover RINEX v3.04 observation (.obs) and navigation (.nav) files
./build/libgnss-recv-e1b-cli \
  -f /path/to/rover_capture.bin \
  --obs-out-fmt rinex3 \
  --rinex-obs rover_e1b.obs \
  --rinex-nav rover_e1b.nav \
  --obs-rate 10
```

*(Pass `--obs-out-fmt rinex4` for RINEX v4.00 with ``> EPH Exx INAV`` blocks, or `--obs-out-fmt both` to emit RINEX and RTCM3 simultaneously.)*

---

### 5.2 Mode A: Post-Processed SPP with `rnx2rtkp` / `RTKPOST`

#### Command-Line `rnx2rtkp` (Single Point Positioning, `-p 0`):
```bash
rnx2rtkp \
  -p 0 \
  -m 10 \
  -f 1 \
  -sys E \
  -o spp_solution_e1b.pos \
  rover_e1b.obs \
  rover_e1b.nav
```

---

### 5.3 Mode B: Post-Processed Kinematic & Static RTK with `rnx2rtkp` / `RTKPOST`

#### Command-Line `rnx2rtkp` — Kinematic RTK (`-p 2`, Continuous AR `-a`) or Fix-and-Hold (`-h`):
```bash
# Replace <base_lat> <base_lon> <base_hgt> with surveyed Base Station WGS-84 LLH (deg, deg, m)
rnx2rtkp \
  -p 2 \
  -m 15 \
  -f 1 \
  -a \
  -t 3.0 \
  -sys E \
  -l <base_lat> <base_lon> <base_hgt> \
  -o rtk_kinematic_e1b.pos \
  rover_e1b.obs \
  base_e1b.obs \
  rover_e1b.nav
```

#### Command-Line `rnx2rtkp` — Static Baseline RTK (`-p 3`):
```bash
rnx2rtkp \
  -p 3 \
  -m 15 \
  -f 1 \
  -h \
  -t 3.0 \
  -sys E \
  -l <base_lat> <base_lon> <base_hgt> \
  -o rtk_static_e1b.pos \
  rover_e1b.obs \
  base_e1b.obs \
  rover_e1b.nav
```

#### GUI Post-Processing with **RTKPOST** & **RTKPLOT**:
1. Open **RTKPOST** (`rtkpost` or `rtkpost_qt`).
2. Select `rover_e1b.obs` under **RINEX OBS: Rover**.
3. For **RTK mode**, select `base_e1b.obs` under **RINEX OBS: Base Station** (leave blank for **SPP mode**).
4. Select `rover_e1b.nav` under **RINEX NAV**.
5. Click **`Options`**:
   - Choose `Single` (SPP), `Kinematic` (RTK), or `Static` (RTK) under **Positioning Mode**.
   - Set **Frequencies** = `L1` and enable **Galileo** (`E`).
   - For RTK mode, enter Base Station coordinates under the **`Positions`** tab.
6. Click **`Execute`** to generate `.pos`, and click **`Plot`** to inspect the trajectory, `FIX`/`FLOAT`/`SINGLE` status flags, residuals, and skyplot in **RTKPLOT**.

---

## 6. In-Process Embedded RTKLIB Mode (`--rtklib-mode spp` / `rtk`)

In addition to connecting a separate external RTKLIB process, `libgnss-recv-e1b` can run RTKLIB's `pntpos()` (SPP) or `rtkpos()` (RTK) directly in-process:

```bash
# In-process RTKLIB Single Point Positioning (pntpos)
./build/libgnss-recv-e1b-cli \
  -f /path/to/capture.bin \
  --rtklib-mode spp \
  --obs-rate 10 \
  -o rtklib_spp.json

# In-process RTKLIB Differential RTK (rtkpos) with Base Station RTCM3 file or TCP stream
./build/libgnss-recv-e1b-cli \
  -f /path/to/rover_capture.bin \
  --rtklib-mode rtk \
  --rtk-base tcp://127.0.0.1:9998 \
  --obs-rate 10 \
  -o rtklib_rtk.json
```

---

## 7. Troubleshooting & Best Practices

1. **Waiting for First Fix (`Q=0` during initial seconds)**:
   - Both SPP (`pntpos`) and RTK (`rtkpos`) require decoded broadcast ephemerides (`1046 (Galileo I/NAV Broadcast Ephemeris)`) for at least 4 visible satellites before computing the first position fix.
   - Galileo I/NAV nominal subframes are 30 seconds long (15 pages × 2 seconds/page, Words 1–4 carrying ephemeris and clock).
2. **Half-Cycle Ambiguity Resolution (`LLI = 2` $\to$ `LLI = 0`)**:
   - Prior to frame synchronization, Costas PLL tracking has a $180^\circ$ half-cycle phase ambiguity (`LLI` bit 1 = `0x02`). Once preamble polarity is confirmed, `libgnss-recv-e1b` clears `LLI` bit 1 so RTKLIB's LAMBDA integer ambiguity resolver can achieve `Q=1 (FIX)`.
3. **Zero-Baseline & Short-Baseline RTK Verification**:
   - To verify carrier-phase RTK convergence (`Q=1 FIX` with `ratio > 3.0`), run a **zero-baseline test** by feeding the same RF capture (or two coherent SDR captures) as both Rover (`rover_e1b.obs`) and Base (`base_e1b.obs`) into `rnx2rtkp -p 2 -a` or `rtkrcv`. The resulting E/N/U baseline scatter will converge to sub-millimeter precision.
