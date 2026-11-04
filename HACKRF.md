# HackRF One Live Real-Time Hardware-in-the-Loop (HIL) Guide — `libgnss-recv-e1b`

This manual provides complete step-by-step instructions for running live real-time **Galileo E1-B** ($F_c = 1575.420\text{ MHz}$) signal acquisition, carrier/code tracking, frame/secondary-code synchronization, navigation telemetry demodulation, and internal WLS/EKF positioning using the **HackRF One** USB SDR at **8.192 MS/s** with active antenna bias-T power (`+3.3 V DC`).

---

## 1. Hardware & RF Front-End Setup

1. **SDR Front-End**: HackRF One (`USB ID 1d50:6089`, firmware `API:1.10` or newer).
2. **Active GNSS Antenna**: Multi-band active GNSS patch/survey antenna connected to the HackRF One SMA port with **Bias-T enabled (`-p 1` / `--bias-tee`)**.
3. **Signal Characteristics**:
   - **Band**: Galileo E1-B ($F_c = 1575.420\text{ MHz}$)
   - **Modulation & Framing**: CBOC(6,1,1/11,+) (4092-chip memory code, 4 ms period, 250 sps I/NAV rate-1/2 Viterbi + CRC-24Q)
   - **Sampling Rate ($F_s$)**: `8.192 MS/s` (`8,192,000 Hz`, `ci8_le` signed 8-bit interleaved I/Q, `16.384 MB/s`)
   - **Front-End Gains**: RF Amp `ON` (`+14 dB`), LNA Gain `32 dB`, Baseband VGA Gain `24 dB`
4. **Constellation & Site Notes**:
   - Demodulates live Galileo I/NAV words (Word Types 1–5) using 64-state soft-LLR Viterbi decoding and CRC-24Q syndrome verification.

### Dual-Reference Geolocation Configuration (`Ref A` vs. `Ref B`)
- **Reference A (`.sigmf-meta` `core:geolocation` Prompt Coordinate)**: `32.7156° N, -117.2245° W, 64.0 m` (GeoJSON `[-117.2245, 32.7156, 64.0]`).
- **Reference B (Physical Bay Club Carmel Valley Antenna Site)**: `32.9434° N, -117.2140° W, 64.0 m` (and nominal `32.9500° N, -117.2200° W, 64.0 m`).
- Because Reference A is located $\approx 26.05\text{ km}$ south of the physical Bay Club Carmel Valley antenna site, the validation runner embeds `[-117.2245, 32.7156, 64.0]` in `.sigmf-meta` while evaluating the `< 1000.0 m` positioning accuracy gate against **both** Reference A and Reference B so the $26.05\text{ km}$ reference-label offset is immediately distinguished from receiver solver error.

Verify HackRF One USB connectivity before starting:
```bash
hackrf_info
```

---

## 2. Synchronize & Build `libgnss-recv-e1b` (Requirement 1.1)

```bash
git pull --ff-only
git submodule update --init --remote --merge
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

---

## 3. Download Latest Ephemeris & Almanac Files (Requirement 1.2)

Download or refresh the latest multi-GNSS broadcast RINEX and Almanac files:
```bash
./build/main-cli --download-almanac
```
Local almanac path used by default:
- `/home/shu/Documents/gnss-implementations/signal-corpus/almanac/galileo_almanac.xml`

---

## 4. Export Dynamic Live `.sigmf-meta` Configuration (Requirement 1.3)

Generate the SigMF v2.0 `.sigmf-meta` configuration file stamped with the current live UTC `core:datetime`, `8.192 MS/s`, `bias_tee: true`, `gnss:positioning_engine: "internal"`, and GeoJSON coordinates `[-117.2245, 32.7156, 64.0]`:

```bash
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --write-default-sigmf examples/libgnss_recv_e1b_default.sigmf-meta
```

---

## 5. Run Live Real-Time HackRF One Validation (Requirements 1.4 & 1.5)

### Option A: Automated Per-Repo Live Real-Time HIL Runner (`examples/`)
This script verifies live HackRF One USB streaming at `8.192 MS/s` with Bias-T ON (`0` USB drops), executes `./build/main-cli` in `-M realtime` mode locked to the **internal positioning engine**, evaluates the 3-tier verification gates (Frame Sync, Navigation Decode, and Dual-Reference `< 1000.0 m` Positioning Accuracy), and saves the 4-panel diagnostic plot and JSON verification receipt:

```bash
python3 examples/libgnss_recv_e1b_hackrf1_realtime_hil.py --mode realtime --max-pos-error 1000.0
```

### Option B: Direct CLI Invocation in Real-Time Mode (`-M realtime`)
```bash
./build/main-cli \
  -M realtime \
  -R hackrf \
  -U usb:0 \
  --fs 8192000 \
  -F ci8 \
  --almanac /home/shu/Documents/gnss-implementations/signal-corpus/almanac/galileo_almanac.xml \
  --lat 32.943400 \
  --lon -117.214000 \
  -P 13,15,27,29,30,34 --rtklib-mode none --alt 64.0 \
  -m "32.943400,-117.214000,64.00" \
  --max-pos-error 1000.0 \
  -v \
  -o tests/output/live_telemetry.json
```

---

## 6. Output Artifacts & Verification Reports

- **Per-Repo Test Report**: `tests/output/test_report.md`
- **Real-Time Verification Receipt JSON**: `examples/libgnss_recv_e1b_hackrf1_realtime_hil_summary.json`
- **4-Panel Diagnostic Plot**: `examples/libgnss_recv_e1b_hackrf1_realtime_hil.png` and `docs/hackrf1_live_libgnss-recv-e1b.png`
