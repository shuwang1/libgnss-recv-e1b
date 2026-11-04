# Using `libgnss-recv-e1b` with a Separate and Remote RTKLIB / RTKNAVI SPP or RTK Positioning Engine

This manual provides step-by-step instructions for using **`libgnss-recv-e1b`** (C99/C11 **Galileo E1-B I/NAV CBOC(6,1,1/11) (1575.42 MHz)** software-defined radio receiver) with a **separate and remote RTKLIB or RTKNAVI instance** as either a **Single Point Positioning (SPP)** or **Carrier-Phase Real-Time Kinematic (RTK)** positioning engine.

---

## Table of Contents

1. [Distributed System Architecture & Network Topology](#1-distributed-system-architecture--network-topology)
2. [Building `libgnss-recv-e1b` on the SDR Host](#2-building-repo_name-on-the-sdr-host)
3. [CLI Flags for Remote RTKLIB / RINEX / RTCM3 Integration](#3-cli-flags-for-remote-rtklib--rinex--rtcm3-integration)
4. [Real-Time SPP & RTK with a Separate & Remote `RTKNAVI` (GUI) or `rtkrcv` (CLI) over TCP/IP](#4-real-time-spp--rtk-with-a-separate--remote-rtknavi-gui-or-rtkrcv-cli-over-tcpip)
   - [4.1 Step 1: Start `libgnss-recv-e1b` on the Edge SDR Host (`<ROVER_IP>:9999`)](#41-step-1-start-repo_name-on-the-edge-sdr-host-rover_ip9999)
   - [4.2 Network Firewall, SSH Tunneling & WAN NTRIP Relay (`str2str`)](#42-network-firewall-ssh-tunneling--wan-ntrip-relay-str2str)
   - [4.3 Mode A: Remote `RTKNAVI` / `rtkrcv` as a Single Point Positioning (SPP) Engine](#43-mode-a-remote-rtknavi--rtkrcv-as-a-single-point-positioning-spp-engine)
   - [4.4 Mode B: Remote `RTKNAVI` / `rtkrcv` as a Carrier-Phase Differential RTK Engine](#44-mode-b-remote-rtknavi--rtkrcv-as-a-carrier-phase-differential-rtk-engine)
   - [4.5 Distributed Dual-SDR Base (`<BASE_IP>:9998`) + Rover (`<ROVER_IP>:9999`) RTK Setup](#45-distributed-dual-sdr-base-base_ip9998--rover-rover_ip9999-rtk-setup)
5. [Offline / Batch SPP & RTK with a Separate `rnx2rtkp` (CLI) or `RTKPOST` (GUI)](#5-offline--batch-spp--rtk-with-a-separate-rnx2rtkp-cli-or-rtkpost-gui)
   - [5.1 Step 1: Export RINEX v3.04 / v4.00 Observation & Navigation Files](#51-step-1-export-rinex-v304--v400-observation--navigation-files)
   - [5.2 Mode A: Post-Processed SPP with `rnx2rtkp` / `RTKPOST`](#52-mode-a-post-processed-spp-with-rnx2rtkp--rtkpost)
   - [5.3 Mode B: Post-Processed Kinematic & Static RTK with `rnx2rtkp` / `RTKPOST`](#53-mode-b-post-processed-kinematic--static-rtk-with-rnx2rtkp--rtkpost)
6. [In-Process Embedded RTKLIB Mode (`--rtklib-mode spp` / `rtk`)](#6-in-process-embedded-rtklib-mode---rtklib-mode-spp--rtk)
7. [Troubleshooting & Best Practices](#7-troubleshooting--best-practices)

---

## 1. Distributed System Architecture & Network Topology

`libgnss-recv-e1b` embeds the **`gnss_rtklib_bridge`** engine (`gnss_rtklib_bridge.h`), which extrapolates asynchronous per-channel correlation dumps ($k_{\text{dump}}$) to a **common receiver observation epoch** ($k_{\text{rx}}$) at `--obs-rate` Hz (`gnss_rtk_extrapolate_obs()`), maintaining strict carrier-code phase-rate coherence ($|\lambda \Delta L - \Delta P| = 0$) required for remote RTK integer ambiguity resolution (`SOLQ_FIX`).

In a distributed deployment, `libgnss-recv-e1b` runs on the **Edge SDR Host** (attached to an RTL-SDR, HackRF One, USRP, BladeRF, PlutoSDR, or IQ capture file) and streams standard **RTCM v3.3 MSM7 + Broadcast Ephemeris** frames over TCP/IP to a **separate and remote Positioning Workstation or Cloud Server** running `RTKNAVI` or `rtkrcv`:

```
+------------------------------------+         TCP/IP (LAN / WAN / VPN / SSH)         +----------------------------------------+
| Edge Rover SDR Host (<ROVER_IP>)   | =============================================> | Remote Positioning Host (<REMOTE_IP>)  |
|                                    |   RTCM v3.3 Stream (tcp://<ROVER_IP>:9999)     |                                        |
|  RF Front-End / Baseband File      |   - 1097 (Galileo MSM7)                      |  RTKNAVI (Windows/Linux GUI)           |
|       |                            |   - 1046 (Galileo I/NAV Broadcast Ephemeris) |     OR                                 |
|       v                            |                                                |  rtkrcv (Linux/Cloud CLI Daemon)       |
|  libgnss-recv-e1b                 |                                                |     |                                  |
|  (--rtcm-out tcp://0.0.0.0:9999)   |         Optional Base Station RTCM v3.3        |     +--> Mode A: Standalone SPP (Q=5)  |
+------------------------------------+   (tcp://<BASE_IP>:9998 or NTRIP Caster:2101)  |     +--> Mode B: Kinematic/Static RTK  |
                                       =============================================> |          (Q=2 FLOAT -> Q=1 FIX)        |
+------------------------------------+                                                +----------------------------------------+
| Base Station Host (<BASE_IP>)      |
|  - NTRIP Caster / CORS Reference   |
|  - Or 2nd libgnss-recv-e1b         |
|    (--rtcm-out tcp://0.0.0.0:9998)|
+------------------------------------+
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

## 2. Building `libgnss-recv-e1b` on the SDR Host

```bash
cmake -S . -B build && cmake --build build -j$(nproc)
```

---

## 3. CLI Flags for Remote RTKLIB / RINEX / RTCM3 Integration

| CLI Option | Values / Format | Default | Description |
| :--- | :--- | :--- | :--- |
| `--obs-out-fmt <fmt>` | `none`, `rinex3`, `rinex4`, `rtcm3`, `both` | `none` | Select observation & navigation output format |
| `--rinex-obs <path>` | `<file>.obs` | `""` | Output RINEX v3.04 or v4.00 observation file path |
| `--rinex-nav <path>` | `<file>.nav` | `""` | Output RINEX v3.04 or v4.00 broadcast navigation file path |
| `--rtcm-out <uri>` | `<file>.rtcm3`, `tcp://0.0.0.0:9999`, or `:9999` | `""` | Output RTCM v3.3 file path or non-blocking TCP server bind URI (`0.0.0.0` accepts remote connections) |
| `--rtcm-msm <4\|7>` | `4` (MSM4) or `7` (MSM7) | `7` | RTCM v3.3 Multiple Signal Message precision level (`7` = high-precision for RTK) |
| `--rtklib-mode <mode>` | `none`, `spp`, `rtk`, `external` | `none` | `none`: native receiver WLS/EKF; `spp`: embedded RTKLIB `pntpos()`; `rtk`: embedded `rtkpos()`; `external`: stream to separate/remote `RTKNAVI`/`rtkrcv` |
| `--rtk-base <uri>` | `<base>.rtcm3` or `tcp://<BASE_IP>:9998` | `""` | Base station RTCM v3.3 input stream/file for embedded differential RTK mode |
| `--obs-rate <Hz>` | `1.0` .. `20.0` | `10.0` | Common-reception-time observation measurement rate in Hz |
| `-E, --elevation <deg>` | `0.0` .. `90.0` | `10.0` | Minimum satellite elevation mask angle in degrees |

---

## 4. Real-Time SPP & RTK with a Separate & Remote `RTKNAVI` (GUI) or `rtkrcv` (CLI) over TCP/IP

### 4.1 Step 1: Start `libgnss-recv-e1b` on the Edge SDR Host (`<ROVER_IP>:9999`)

On the **Edge SDR Host** (assume its IP address is `<ROVER_IP>`, e.g. `192.168.1.50`, or `127.0.0.1` if running on the same machine), bind the non-blocking RTCM v3.3 TCP server to `0.0.0.0:9999` so remote hosts can connect:

#### From Live SDR Hardware (e.g., RTL-SDR Blog V4 or HackRF One on Edge Host):
```bash
# On Edge SDR Host (<ROVER_IP>, e.g. 192.168.1.50):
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

#### From a Recorded Baseband File on the Edge SDR Host:
```bash
# On Edge SDR Host (<ROVER_IP>, e.g. 192.168.1.50):
./build/libgnss-recv-e1b-cli \
  -f /path/to/capture.bin \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9999 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10
```

---

### 4.2 Network Firewall, SSH Tunneling & WAN NTRIP Relay (`str2str`)

Depending on the network link between the **Edge SDR Host** (`<ROVER_IP>`) and the **Remote RTKLIB / RTKNAVI Host**:

1. **Direct LAN / VPN Connection**:
   - Ensure TCP port `9999` is open on the Edge SDR Host:
     ```bash
     sudo ufw allow 9999/tcp
     ```
   - Point the remote `RTKNAVI` or `rtkrcv` directly to `<ROVER_IP>:9999` (e.g., `192.168.1.50:9999`).

2. **SSH Port Forwarding (Traversing Firewalls / NAT)**:
   - From the **Remote Positioning Workstation**, forward local port `9999` (and optional Base port `9998`) over SSH:
     ```bash
     ssh -N -L 9999:127.0.0.1:9999 user@<ROVER_IP>
     ```
   - Then connect `RTKNAVI` or `rtkrcv` on the remote workstation to `127.0.0.1:9999`.

3. **Pushing from a NAT-ed Edge SDR Host to a Remote Cloud Server or NTRIP Caster via `str2str`**:
   - If the Edge SDR Host is behind cellular/CGNAT and cannot accept inbound TCP connections, run `str2str` on the Edge SDR Host to push the local stream out to a remote NTRIP caster or remote TCP server:
     ```bash
     # Push local RTCM3 stream from Edge SDR Host to a remote NTRIP Caster
     str2str -in tcpcli://127.0.0.1:9999 -out ntrips://:password@<REMOTE_CASTER_IP>:2101/SDR_E1B
     ```

---

### 4.3 Mode A: Remote `RTKNAVI` / `rtkrcv` as a Single Point Positioning (SPP) Engine

Use this mode on the **Remote Positioning Host** when computing standalone Single Point Positioning (`pntpos`, `Q=5`) from the remote Rover SDR stream without a differential base station.

#### Option 1: Using Remote **RTKNAVI** (GUI) for SPP
1. Launch **RTKNAVI** (`rtknavi` on Windows or `rtknavi_qt` on Linux) on the remote workstation.
2. Click **`I` (Input Streams)**:
   - Check **`(1) Rover`**:
     - **Type**: `TCP Client`
     - **Format**: `RTCM 3`
     - Click **`...` (Opt)** and set:
       - **Server Address**: `<ROVER_IP>` (e.g., `192.168.1.50`, or `127.0.0.1` if using SSH tunnel)
       - **Port**: `9999`
   - Leave **`(2) Base Station`** and **`(3) Correction`** unchecked.
3. Click **`Options...`**:
   - **`Setting1` Tab**:
     - **Positioning Mode**: `Single`
     - **Frequencies**: `L1`
     - **Elevation Mask**: `10` deg
     - **Ionosphere Correction**: `Broadcast`
     - **Troposphere Correction**: `Saastamoinen`
     - **Navigation System**: Check **Galileo** (`E`).
4. Click **`Start`**.
   - The Rover input LED turns **green** as remote RTCM v3.3 MSM7 (`1097 (Galileo MSM7)`) packets arrive over the network.
   - Once at least 4 satellites decode their broadcast ephemerides (`1046 (Galileo I/NAV Broadcast Ephemeris)`), `RTKNAVI` switches to **`SINGLE`** (`Q=5`) and displays real-time 3D position, velocity, and DOP.

#### Option 2: Using Remote **`rtkrcv`** (CLI) for SPP
On the **Remote Positioning Host**, create `rtkrcv_remote_spp_e1b.conf` (replace `192.168.1.50` with your `<ROVER_IP>`):

```ini
# rtkrcv_remote_spp_e1b.conf — Remote Single Point Positioning (SPP) Engine
console-passwd     = admin
console-timetype   = gpst
console-soltype    = deg

# Input Stream 1: Remote Rover SDR RTCM3 TCP Server (<ROVER_IP>:9999)
inpstr1-type       = tcpcli
inpstr1-path       = 192.168.1.50:9999
inpstr1-format     = rtcm3
inpstr2-type       = off

# Output Stream 1: Position file and/or local TCP output port
outstr1-type       = file
outstr1-path       = remote_spp_e1b.pos
outstr1-format     = llh

# SPP Positioning Options
pos1-posmode       = single       # Standalone Single Point Positioning (pntpos)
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

Start the remote `rtkrcv` engine:
```bash
rtkrcv -s -o rtkrcv_remote_spp_e1b.conf
```

Monitor the remote receiver from the interactive `rtkrcv` shell:
```text
rtkrcv> status 1
rtkrcv> satellite 1
rtkrcv> observ 1
rtkrcv> stream
```

---

### 4.4 Mode B: Remote `RTKNAVI` / `rtkrcv` as a Carrier-Phase Differential RTK Engine

Use this mode on the **Remote Positioning Host** to compute centimeter-level **`FIX` (`Q=1`)** or decimeter-level **`FLOAT` (`Q=2`)** carrier-phase Real-Time Kinematic solutions by combining the remote Rover SDR stream (`<ROVER_IP>:9999`) with a remote Base Station stream (`<BASE_IP>:9998` or an NTRIP Caster).

#### Option 1: Using Remote **RTKNAVI** (GUI) for Kinematic / Static RTK
1. Launch **RTKNAVI** on the remote workstation and click **`I` (Input Streams)**:
   - Check **`(1) Rover`**:
     - **Type**: `TCP Client` $\to$ **Server Address**: `<ROVER_IP>` (e.g., `192.168.1.50`), **Port**: `9999`.
     - **Format**: `RTCM 3`.
   - Check **`(2) Base Station`**:
     - **Type**: `TCP Client` $\to$ **Server Address**: `<BASE_IP>` (e.g., `192.168.1.51`), **Port**: `9998`
       *(or select **`NTRIP Client`** and enter your CORS / NTRIP Caster address, port `2101`, mountpoint, username, and password)*.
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
     - Under **Base Station**, choose **`RTCM Antenna Position`** (if the base stream includes RTCM `1005`/`1006` ARP messages) or enter the surveyed Base Station **`Lat/Lon/Height`** (deg, m) / **`ECEF-X/Y/Z`** (m).
3. Click **`Start`**.
   - `RTKNAVI` connects over the network to both the Rover SDR (`<ROVER_IP>:9999`) and Base Station (`<BASE_IP>:9998`), forms double-differenced carrier-phase and code observables, and transitions from **`SINGLE` (`Q=5`)** $\to$ **`FLOAT` (`Q=2`)** $\to$ **`FIX` (`Q=1`)**.

#### Option 2: Using Remote **`rtkrcv`** (CLI) for Kinematic / Static RTK
On the **Remote Positioning Host**, save `rtkrcv_remote_rtk_e1b.conf` (replace `192.168.1.50` with `<ROVER_IP>` and `192.168.1.51` with `<BASE_IP>`):

```ini
# rtkrcv_remote_rtk_e1b.conf — Remote Carrier-Phase Differential RTK Engine (rtkpos)
console-passwd     = admin
console-timetype   = gpst
console-soltype    = deg

# Input Stream 1: Remote Rover SDR RTCM3 Stream (<ROVER_IP>:9999)
inpstr1-type       = tcpcli
inpstr1-path       = 192.168.1.50:9999
inpstr1-format     = rtcm3

# Input Stream 2: Remote Base Station RTCM3 Stream (<BASE_IP>:9998 or ntripcli)
# For NTRIP Caster, set: inpstr2-type = ntripcli, inpstr2-path = user:pass@caster.example.com:2101/MOUNT
inpstr2-type       = tcpcli
inpstr2-path       = 192.168.1.51:9998
inpstr2-format     = rtcm3

# Output Stream 1: RTK Position Solution File
outstr1-type       = file
outstr1-path       = remote_rtk_e1b.pos
outstr1-format     = llh

# RTK Positioning Configuration
pos1-posmode       = kinematic    # (kinematic, static, or movingbase)
pos1-frequency     = l1
pos1-soltype       = forward
pos1-elmask        = 15.0
pos1-ionoopt       = brdc
pos1-tropopt       = saas
pos1-sateph        = brdc
pos1-navsys        = 8            # (8:gal)

# Integer Carrier-Phase Ambiguity Resolution (LAMBDA)
pos2-armode        = fix-and-hold # (off, continuous, instantaneous, fix-and-hold)
pos2-gloarmode     = off          # (off, on, autocal)
pos2-bdsarmode     = on
pos2-arthres       = 3.0          # LAMBDA ratio-test threshold (>= 3.0)
pos2-arlockcnt     = 5            # Min lock count before ambiguity resolution
pos2-arelmask      = 15.0         # Min elevation (deg) for ambiguity resolution
pos2-slipthres     = 0.05         # Cycle-slip threshold (m)
pos2-maxage        = 30.0         # Max differential age (s)

# Surveyed Base Station Antenna Position (use "rtcm" if stream broadcasts 1005/1006, or "llh")
ant2-postype       = llh          # (llh, xyz, rtcm)
ant2-pos1          = 34.00000000  # Base Station Latitude (deg)
ant2-pos2          = 108.00000000 # Base Station Longitude (deg)
ant2-pos3          = 450.000      # Base Station Ellipsoidal Height (m)

out-solformat      = llh
out-outhead        = on
out-degform        = deg
```

Launch the remote RTK positioning daemon:
```bash
rtkrcv -s -o rtkrcv_remote_rtk_e1b.conf
```

---

### 4.5 Distributed Dual-SDR Base (`<BASE_IP>:9998`) + Rover (`<ROVER_IP>:9999`) RTK Setup

You can deploy two separate SDR nodes running `libgnss-recv-e1b` across your network — one stationary node acting as the **Base Station** (`<BASE_IP>:9998`) and one mobile/rover node acting as the **Rover** (`<ROVER_IP>:9999`) — and run `RTKNAVI` or `rtkrcv` on a third remote workstation:

```bash
# 1. On Base Station SDR Host (<BASE_IP>, e.g. 192.168.1.51):
./build/libgnss-recv-e1b-cli \
  -M realtime -U 0 -R rtlsdr --bias-tee \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9998 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10

# 2. On Rover SDR Host (<ROVER_IP>, e.g. 192.168.1.50):
./build/libgnss-recv-e1b-cli \
  -M realtime -U 0 -R rtlsdr --bias-tee \
  --obs-out-fmt rtcm3 \
  --rtcm-out tcp://0.0.0.0:9999 \
  --rtcm-msm 7 \
  --rtklib-mode external \
  --obs-rate 10

# 3. On Remote Positioning Workstation (<REMOTE_IP>):
rtkrcv -s -o rtkrcv_remote_rtk_e1b.conf
```

---

## 5. Offline / Batch SPP & RTK with a Separate `rnx2rtkp` (CLI) or `RTKPOST` (GUI)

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

*(Pass `--obs-out-fmt rinex4` for RINEX v4.00 with ``> EPH Exx INAV`` blocks, or `--obs-out-fmt both` to emit RINEX files and a live RTCM3 TCP stream simultaneously.)*

If running on a headless remote SDR node, copy the generated RINEX files to your positioning workstation:
```bash
scp user@<ROVER_IP>:rover_e1b.obs user@<ROVER_IP>:rover_e1b.nav ./
```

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

In addition to streaming to a separate and remote RTKLIB/RTKNAVI host, `libgnss-recv-e1b` can execute RTKLIB's `pntpos()` (SPP) or `rtkpos()` (RTK, pulling base corrections from a remote `--rtk-base tcp://<BASE_IP>:9998` server) directly in-process:

```bash
# In-process RTKLIB Single Point Positioning (pntpos)
./build/libgnss-recv-e1b-cli \
  -f /path/to/capture.bin \
  --rtklib-mode spp \
  --obs-rate 10 \
  -o rtklib_spp.json

# In-process RTKLIB Differential RTK (rtkpos) pulling Base Station RTCM3 from a remote TCP server
./build/libgnss-recv-e1b-cli \
  -f /path/to/rover_capture.bin \
  --rtklib-mode rtk \
  --rtk-base tcp://<BASE_IP>:9998 \
  --obs-rate 10 \
  -o rtklib_rtk.json
```

---

## 7. Troubleshooting & Best Practices

1. **Waiting for First Fix (`Q=0` during initial seconds)**:
   - Both SPP (`pntpos`) and RTK (`rtkpos`) require decoded broadcast ephemerides (`1046 (Galileo I/NAV Broadcast Ephemeris)`) for at least 4 visible satellites before computing the first position fix.
   - Galileo I/NAV nominal subframes are 30 seconds long (15 pages × 2 seconds/page, Words 1–4 carrying ephemeris and clock).
2. **Verifying Remote TCP Connectivity**:
   - From the remote positioning workstation, verify that the Edge SDR Host's RTCM v3.3 TCP port is reachable before starting `RTKNAVI` / `rtkrcv`:
     ```bash
     nc -zv <ROVER_IP> 9999
     ```
3. **Half-Cycle Ambiguity Resolution (`LLI = 2` $\to$ `LLI = 0`)**:
   - Prior to frame synchronization, Costas PLL tracking has a $180^\circ$ half-cycle phase ambiguity (`LLI` bit 1 = `0x02`). Once preamble polarity is confirmed, `libgnss-recv-e1b` clears `LLI` bit 1 so RTKLIB's LAMBDA integer ambiguity resolver can achieve `Q=1 (FIX)`.
4. **Zero-Baseline & Short-Baseline RTK Verification**:
   - To verify end-to-end network RTK convergence (`Q=1 FIX` with `ratio > 3.0`), run a **zero-baseline test** by feeding the same RF capture (or two coherent SDR captures) as both Rover (`<ROVER_IP>:9999`) and Base (`<BASE_IP>:9998`) into remote `RTKNAVI` or `rtkrcv`. The resulting E/N/U baseline scatter will converge to sub-millimeter precision.
