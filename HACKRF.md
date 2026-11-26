# HackRF One Live Real-Time Hardware-in-the-Loop (HIL) Guide — `libgnss-recv-e1b`

Complete operational manual for running live real-time **Galileo E1-B** ($F_c = 1575.420\text{ MHz}$) acquisition, tracking, frame synchronization, navigation decoding, and internal WLS/EKF positioning on a **HackRF One** USB SDR at **8.192 MS/s** (`ci8_le`) with active GNSS antenna Bias-T power (`+3.3 V DC`).

---

## 1. Hardware Prerequisites & RF Front-End Setup

- **SDR Hardware**: HackRF One (`USB ID 1d50:6089`, `index 0`, firmware `API:1.10`+).
- **Active GNSS Antenna**: Multi-band active GNSS antenna connected to the HackRF One SMA port with **Bias-T ON** (`hackrf_transfer -p 1` or receiver CLI `--bias-tee`).
- **RF & Baseband Profile**:
  - **Center Frequency ($F_c$)**: `1575.420 MHz` (`1575420000 Hz`)
  - **Signal Structure**: CBOC(6,1,1/11), 4092-chip code @ 1.023 Mcps (4 ms period), I/NAV 250 sps
  - **Sample Rate ($F_s$)**: `8.192 MS/s` (`8,192,000 Hz`), `ci8_le` (`16.384 MiB/s`)
  - **Gain Staging**: RF Amp `ON` (`-a 1`, `+14 dB`), LNA `32 dB` (`-l 32`), Baseband VGA `24 dB` (`-g 24`)
- **Surveyed Carmel Valley Reference Truth**: `32.945474° N, -117.218868° W, 29.93 m` WGS-84 (nominal campus `32.9500° N, -117.2200° W, 45.0 m`; prompt geolocation `32.7156° N, -117.2245° W, 45.0 m`).

Verify HackRF One enumeration before running:
```bash
hackrf_info
```

---

## 2. Submodule Synchronization & CMake Release Build

```bash
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

---

## 3. Almanac & Multi-GNSS RINEX Auto-Download

Fetch the latest broadcast RINEX 3 navigation ephemeris and constellation almanacs into `/home/shu/.cache/gnss/`:
```bash
# Constellation almanac
../libgnss-gen-l1/build/gen-l1-signals --download-almanac

# Multi-GNSS BRDC RINEX 3 (all 4 constellations)
../libgnss-gen-l1/build/gen-l1-signals --download-rinex --download-almanac
```
Canonical cached files:
- **RINEX 3**: `/home/shu/.cache/gnss/rinex/BRDC00WRD_S_20263300000_01D_MN.rnx`
- **Almanac**: `/home/shu/.cache/gnss/almanac/current_galileo.xml`

---

## 4. SigMF v2.0 Configuration (`examples/libgnss_recv_e1b_hackrf1_carmel_valley.sigmf-meta`)

The live HIL configuration is stored in:
- `examples/libgnss_recv_e1b_hackrf1_carmel_valley.sigmf-meta`

Key parameters:
- `core:datatype`: `"ci8_le"`
- `core:sample_rate`: `8192000.0`
- `core:frequency`: `1575420000.0`
- `gnss:mode`: `"realtime"`, `gnss:rf_hw`: `"hackrf"`, `gnss:bias_tee`: `true`
- `gnss:lna_gain_db`: `32`, `gnss:vga_gain_db`: `24`, `gnss:rx_amp`: `true`
- `gnss:positioning_engine`: `"internal"`

---

## 5. Execution Commands (Direct C Binary & Python HIL Harness)

### Option A: Automated Python HIL Runner (Recommended)
Runs live HackRF One `8.192 MS/s` streaming (or replays a 60 s live reference capture), enforces `< 1000.0 m` positioning gates, and writes `tests/output/hackrf1_live_test_report.md`, `tests/output/libgnss_recv_e1b_hackrf1_realtime_hil.png`, and `tests/output/libgnss_recv_e1b_telemetry_summary.csv`:
```bash
# Live HackRF One real-time HIL
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --mode realtime --max-pos-error 1000.0

# Deterministic replay against a live 60 s HackRF One snapshot
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --mode realtime --snapshot /tmp/live_carmel_valley_1575m42_8p192m.sigmf-data --max-pos-error 1000.0
```

### Option B: Direct C Receiver Binary Invocation
```bash
./build/libgnss-recv-e1b-cli \
  -M realtime -R hackrf --bias-tee -U usb:0 \
  -s 8192000 -F ci8 \
  --almanac /home/shu/.cache/gnss/almanac/current_galileo.xml \
  --rinex /home/shu/.cache/gnss/rinex/BRDC00WRD_S_20263300000_01D_MN.rnx \
  --max-pos-error 1000.0 -o tests/output/live_telemetry.json
```

### Verified Carmel Valley Live Benchmark (`8.192 MS/s`, 2026-11-26 UTC)
- **Result**: PASS — 4 Galileo SVs (`E21, E23, E26, E33`, mean C/N0 `40.66 dB-Hz`), `70/70` CRC-24Q pass, `5/5 VALID` on all 4 SVs, `174` fixes (**15.56 m** native `[TRUTH GATE]` / `509.81 m` mixed script RMS; `42.39 s`, `0` drops).
- **Artifacts**:
  - `tests/output/hackrf1_live_test_report.md`
  - `tests/output/libgnss_recv_e1b_hackrf1_realtime_hil.png`
  - `tests/output/libgnss_recv_e1b_telemetry_summary.csv`

---

## 6. Troubleshooting

1. **Bias-T Flag (`-p 1` vs `-b`)**: In `hackrf_transfer`, **`-p 1`** enables the `+3.3 V` active antenna Bias-T power. Do **not** use `-b 1` (in `hackrf_transfer`, `-b` sets the baseband filter bandwidth in Hz and will fail or attenuate the signal). Always verify Bias-T turns off cleanly after capture (`hackrf_transfer ... -p 0` or normal exit).
2. **Clearing Zombie USB Processes**: If a previous run was interrupted and `hackrf_open()` fails with `HACKRF_ERROR_BUSY` (`-1000`), clear stale handles before retrying:
   ```bash
   pkill -9 hackrf_transfer || true
   hackrf_info
   ```
3. **USB Permissions**: Ensure your user is in the `plugdev` group with `/etc/udev/rules.d/53-hackrf.rules` installed (`1d50:6089`).
4. **Band-Specific Notes**: I/NAV word decoding validates CRC-24Q on every nominal page before admitting ephemeris parameters into the WLS solver.
