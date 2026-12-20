# libgnss-recv-e1b

[![CI](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/ci.yml/badge.svg)](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/ci.yml)[![Dependabot Updates](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/dependabot/dependabot-updates/badge.svg)](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/dependabot/dependabot-updates)[![Documentation](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/docs.yml/badge.svg)](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/docs.yml)

A Galileo **E1-B** software receiver in C, it turns raw SDR IQ samples into per-satellite
**measurements and decoded ephemerides**: acquisition → tracking → I/NAV decode.
It also carries a single-point position engine — a GSC XML almanac propagator with a
weighted least-squares fix, Sagnac compensation and an altitude constraint
(`source/pvt_engine.c`, NMEA out) — and an inline WLS over decoded broadcast
ephemerides. Measurements and ephemerides stay consumable by an external solver
(e.g. RTKLIB).

```
IQ samples ──▶ Acquisition ──▶ Tracking ──▶ I/NAV decode ──▶ measurements
 (file)        (FFT search)   (FLL·PLL·DLL)  (Viterbi+CRC)     + ephemeris (JSON)
```

## Scope

Galileo E1-B only:
- **Acquisition** — FFT code-phase × Doppler search (BOC(1,1) replica), CN0 estimate.
- **Tracking** — carrier FLL + Costas PLL with **adaptive bandwidth** (wide during
  pull-in, narrow once phase-locked), code DLL with a PI rate-trim integrator,
  carrier-aided code loop, and the Galileo **half-symbol-rate false-lock monitor**.
  PLL and DLL are switchable between DEFAULT (current K&H + custom PI rate-trim),
  Kaplan-Hegarty (standard), and Tustin (bilinear z-transform) formulations.
- **I/NAV decode** — page-part sync (resolving the Costas 180° and half-rate (−1)ⁿ
  ambiguities) → 30×8 de-interleave → **soft-decision** K=7 rate-1/2 Viterbi → CRC-24Q → word types
  1–5 → ephemeris + GST transmit-time anchor.
- **Output** — per-SV `(trk_phase, code_off, doppler, cn0, carrier_cyc)` measurements,
  decoded ephemeris and a GST `t_tx`, as JSON or a human table.
- **Position** — weighted least-squares single-point fix from two sources: the GSC XML
  almanac via `source/pvt_engine.c` (Sagnac Earth-rotation compensation, ellipsoidal
  altitude constraint), and inline in `source/e1b_statemachine.c` from decoded broadcast
  ephemerides (NMEA to stdout, gated on `e1b_ephemeris_is_valid`). The almanac path does
  not consume I/NAV, so it works at sample rates where decode does not.

Not ported (present in the Rust original): GPS/QZSS L1 C/A, SBAS, OSNMA, the
egui UI, plotting, RINEX I/O, live rtl-sdr, and the PocketSDR RAW16 image-reject
input path.

## Dependencies

Vendored under `lib/`:
- **`libgnss-codes`** (submodule) — `gencode_E1B` supplies the 4092-chip E1-B
  memory code; we apply BOC(1,1) on top.
- **`libgnss-coding`** (submodule) — CRC/coding utilities. Provides
  `calc_crc24q` (table-driven, byte-aligned) and `calc_crc24q_bits`
  (bit-serial, for non-byte-aligned frames such as the 196-bit I/NAV page).
  The receiver's `inav.c` carries its own bit-serial CRC-24Q for the I/NAV
  decode path; both implementations are verified equivalent.
- **`pffft`** (vendored source) — the FFT engine for acquisition.
- **`log`** (vendored) — minimal logging library.
- **`unity`** (vendored) — ThrowTheSwitch Unity test framework.

System requirements: C11 compiler (GCC or Clang), CMake ≥ 3.10, libm.
See [INSTALL.md](INSTALL.md) for detailed build instructions.

## Build

```sh
git submodule update --init --recursive
cmake -B build
cmake --build build
```

Two test gates, both run from `build/`:

```sh
cd build && ctest -L e1b --output-on-failure   # this repo's own suite
cd build && ctest --output-on-failure          # everything registered
```

Count them rather than trusting prose — `ctest -N -L e1b | tail -1` prints
`Total Tests: 24` standalone and `Total Tests: 28` when the sibling
`../libgnss-gen-e1b` tree is present (four generator-dependent validation tests).
The vendored dependency suites are forced off with `BUILD_TESTING=OFF`, so plain
`ctest -N | tail -1` reports the same 24/28 count. The `e1b` label is applied to
every test registered in this repo's top-level `CMakeLists.txt`, derived from
that directory's `TESTS` property instead of a hand-kept list, so the label set
and the documented count cannot drift apart.

Note that `ctest -N` right-aligns single-digit indices (`  Test  #1:` with two
spaces), so counting lines with a `Test #` pattern silently drops tests 1–9 —
read the `Total Tests:` line.

## Usage

The receiver CLI provides both unified dual-mode operation and legacy options:

### Unified Dual-Mode Execution
```sh
# Zero-Flag Auto-Discovery (Infers format, fs, duration, IF, and solver config from companion .sigmf-meta or .yaml)
./build/libgnss-recv-e1b-cli -f /tmp/test.bin

# Explicit Configuration Loading
./build/libgnss-recv-e1b-cli -c /tmp/test.bin.sigmf-meta

# Post-Processing Mode with HackRF IQ capture
./build/libgnss-recv-e1b-cli \
  -M post-proc \
  -f /tmp/live_hackrf_8192k_e1b.bin \
  -F ci8 \
  --fs 8192000 \
  -m "32.9434,-117.2140,64.0" \
  --max-pos-error 100.0 \
  -v

# Real-Time Native Zero-Cache RTL-SDR Streaming @ 2.56 MS/s (gnss_rxcap_v1 via dlopen)
./build/libgnss-recv-e1b-cli \
  -M realtime \
  -R rtlsdr \
  -U 0 \
  --fs 2560000 \
  --bias-tee \
  --num-sec 90 \
  -m "32.945474,-117.218868,30.53" \
  -o phase5_e1b_c_live90s.json

# Real-Time Streaming Mode with HackRF One
./build/libgnss-recv-e1b-cli \
  -M realtime \
  -R hackrf \
  -U usb:0 \
  -m "32.9434,-117.2140,64.0" \
  --overflow drop-oldest \
  --max-pos-error 100.0 \
  -v
```

---

## 🎛️ 4-Tier CLI ↔ SigMF Precedence Engine & Zero-Flag Execution

The receiver integrates the unified 4-tier non-destructive configuration hierarchy:

$$\text{Tier 1: Explicit CLI Flag } (\texttt{*\_set == true}) \succ \text{Tier 2: Explicit Config } (\texttt{-c / --config}) \succ \text{Tier 3: Companion Metadata } (\texttt{<file>.sigmf-meta}, \texttt{<stem>.sigmf-meta}, \texttt{<file>.yaml}) \succ \text{Tier 4: Defaults / HW Profiles}$$

- **Zero-Flag Execution**: When invoked with only `-f <file>.bin`, the receiver automatically discovers `<file>.bin.sigmf-meta` (primary) or `<stem>.sigmf-meta` (fallback), inferring sample format (`ci8`, `cu8`, `ci16`, `cf32`), sample rate, duration, IF, and solver configuration. Companion simulation metadata never supplies ground truth or aiding coordinates (SH-INT-01); pass `-m/--truth` explicitly to enable truth scoring.
- **Strict Flag Isolation**: Flag `-m` is strictly reserved for ground truth (`--truth`); flag `-M` is strictly reserved for operating mode (`--mode=[post-proc|realtime]`).
- **Modulation discovery (`--modulation auto`)**: when metadata does not name the modulation directly, the receiver checks `constellations[].signals[]`, then `gnss_sim:config.modulation`, then `core:description` before defaulting. `cu8` offset-binary I/Q and `ci8`/`ci16` recordings share the same discovery path.
- **Decode and fade robustness**: broadcast ephemerides are accepted up to `10800 s` old. For sampled BOC(1,1), the deep-fade guard uses the maximum of prompt, early, and late tap power (`tap_max_pwr`) so weak-prompt PLL thresholds and bit recovery stay intact while the prompt null passes through the stronger side tap. Non-seekable FIFO/stdin replays report `input_mode="pipe"`.
- **S3 provenance**: every emitted fix records `aiding_flags`, `ever_aided`, `autonomous_eligible`, `nav_source`, and receipt completeness for independent autonomy audits.

---

---

## 📡 SDR Hardware & Real-Time Operation
- **HackRF One**: Live capture and real-time streaming at $8.192\text{ MS/s}$ (`ci8`) with active antenna bias-T (+3.3 V DC). See the step-by-step guide: **[`HACKRF.md`](HACKRF.md)**.
- **RTL-SDR**: Format `cu8` at $2.048\text{ MS/s}$.
- **Lock-Free Drop-Oldest Ring Buffer**: Ring buffer with multi-scale NCO carrier, 4092-chip code, and 4 ms symbol epoch coasting across dropped sample blocks.

---

## Legacy Options Reference

```sh
build/main-cli -f <recording> -t <fmt> --fs <hz> [--fi <hz>] [options]
```

| option | meaning |
|---|---|
| `-t` | `2xf32`, `2xi16`, `2xi16-be`, `2xi8`, `rtlsdr-file`, `i8`, `4bit`, `2bit`, `1bit` |
| `--fs` / `--fi` | sample rate / intermediate frequency (K/M/G suffix ok) |
| `--sats a,b,c` | restrict to these Galileo PRNs (default 1–36) |
| `--skip-sec` / `--num-sec` | start this far into the file / process at most this many seconds |
| `--invert` | recording spectrum is inverted (high-side LO) |
| `-x` | stop once every requested PRN has a valid ephemeris |
| `--json <path>` | write the machine-readable summary (`-` = stdout) |
| `--almanac <path>` / `--download-almanac` | GSC Galileo XML almanac for the position engine — local file, or fetch and cache. The engine is constructed only when one of these is given. |
| `--alt <m>` | altitude constraint for that fix; enabled by default at 100.0 m |
| `-v` | per-SV LOCK/LOST/TRCK logging to stderr |

Independently of `-v`, init warns on stderr when `--fs` is not a rate at which I/NAV
decode has been measured to work, and names the rates that are. Acquisition, tracking
and the almanac position path are unaffected at those rates; the classification lives in
`e1b_fs_decode_status()` in `source/e1b_statemachine.c` and is gated by `test_receiver`.

Example (a Galileo-carrying L1 capture):

```sh
build/main-cli -f capture.2xi16 -t 2xi16 --fs 10M --fi 420K --sats 1,4,9,11,19 -x --json -
```

## Layout

```
include/             public headers
  bits.h             nav bit-field readers (MSB-first)
  channel.h          per-PRN channel: state machine, acquisition, sub-structs
  constants.h        scale/physical constants (ICD LSB values)
  dsp.h              complex sample types, correlation, Doppler mixing, next_pow2
  ephemeris.h        decoded broadcast ephemeris struct + validation
  inav.h             I/NAV Viterbi/CRC/framing + ephemeris extraction
  logger.h           logging framework (leveled + callback-based)
  receiver.h         top-level pipeline + JSON/human reporting
  recording.h        IQ file reader (9 sample formats)
  signal.h           E1-B spreading replica (gencode_E1B + BOC(1,1))
  tracking.h         tracking loops (FLL/PLL/DLL, CN0, false-lock monitor)
source/              implementations (one .c per header)
  coding/            standalone FEC reference (Viterbi, Hamming; not in core lib)
examples/            CLI app + hermetic test programs
  main-cli.c         command-line receiver
  gen.c              synthetic multi-SV recording generator
  selftest.c         spreading code + bit-field sanity
  inavtest.c         FEC/CRC/interleaver/streaming-decode round-trips
  synthtest.c        single-SV acquire + track verification
  e2etest.c          full chain: synth → ephemeris decode
  readtest.c         recording read consistency (needs a file argument)
tests/
  unit/              Unity unit tests (17 files)
  validation/        integration tests (generator → receiver)
lib/                 vendored dependencies (git submodules)
```

## Tests

### Hermetic tests (`examples/`, no recording needed)

| test | what it verifies |
|---|---|
| `selftest` | spreading code + bit-field primitives |
| `inavtest` | FEC round-trip, interleaver, CRC, streaming decode under all carrier ambiguities, full ephemeris encode→decode |
| `synthtest` | synthesize one E1-B SV, verify acquire + track + half-rate snap |
| `e2etest` | synthesize an E1-B SV carrying a real I/NAV ephemeris, verify the full chain decodes a valid ephemeris |

### Unit tests (`tests/unit/`, Unity framework — 17 files)

| test | covers |
|---|---|
| `test_bgd_workaround` | broadcast group-delay / timing-parity handling |
| `test_bits` | `e1b_getbitu`, `e1b_getbits`, `e1b_getbitu2`, `e1b_getbits2`, `e1b_setbitu`, `e1b_xor_bits` |
| `test_carrier_noise` | carrier/noise handling and phase noise behavior |
| `test_signal` | BOC(1,1) code bipolarity, DC balance, autocorrelation peak |
| `test_dsp` | complex arithmetic, norm, correlate, max_with_idx, doppler_shift |
| `test_ephemeris` | init, page popcount, is_valid acceptance/rejection paths |
| `test_inav` | CRC-24Q, conv encoder, interleaver, Viterbi (clean + error correction), encode/decode round-trip |
| `test_output` | measurement/ephemeris reporting |
| `test_pvt_solver` | weighted least-squares fix, ISB state, DOP metrics, and RAIM degraded-PDOP full-set fallback without a second Hatch pass |
| `test_pvt_engine` | GSC-almanac propagation and the altitude-constrained fix against known truth |
| `test_recording` | format parsing, name round-trip, 2xi16/2xf32 file read, missing-file error |
| `test_channel` | init/free lifecycle, PRN validation, code_sp rounding, state machine (idle→acq→idle backoff), signal params, nav init |
| `test_logger` | init, level filtering, sim time, file mirroring, semantic macros, gnss_log callback/level/userdata |
| `test_receiver` | init/free lifecycle, missing file, solver-flag defaults and save/restore on free or failed init, live-engine solver-global restore on setup failure, explicit `--no-tropo`/`--no-iono`/`--no-raim`/`--no-hatch` config propagation, live Hatch default, multi-PRN, config propagation, code_sp consistency, tiny-file run, and the sample-rate decode conformance gate |
| `test_rxcap_e1b` | E1-B realtime capture (`gnss_rxcap_v1`) loader path |
| `test_sigmf_meta` | SigMF datatype, constellation signal, and modulation fallback discovery metadata |
| `test_tracking_kh_dll` | Kaplan-Hegarty / Tustin tracking loop formulations and DLL behavior |

Per-binary case counts are printed by each binary's own Unity summary
(`N Tests 0 Failures`) and are deliberately not duplicated here: a hand-copied count
column is what let this section document a `test_fft` that has never existed in
`tests/unit/`, and quote 6 cases for `test_receiver` when it now has 14.

The rate gate in `test_receiver` classifies every measured `--fs` (including
`8.192 MS/s`) and asserts the init warning is emitted at unvalidated rates such
as `3.069 MS/s`, lists all five decode-validated rates, and is absent at
`4.092 MS/s`; stderr is captured with `dup`/`dup2` so the emission itself is
under test rather than only the status field.

### Validation / integration (`tests/validation/` — 10 files)

| test | description |
|---|---|
| `test_gen_recv` | **libgnss-gen-e1b → receiver**: generator's I/NAV encoder + PHY synthesizer → receiver's full decode chain. Built automatically when `../libgnss-gen-e1b` is present. |
| `validate_e1b_gen_to_recv_e2e.py` | **full CLI integration**: runs the promoted generator CLI and receiver CLI on a 40 s Tokyo BOC(1,1) scenario (`1.0 m` truth gate for `>= 40 s`; `45 m` default for shorter cold-start runs), also runs a zero-flag SigMF discovery pass asserting truth keys stay absent and S3 provenance (`aiding_flags=0`, `autonomous_eligible=true`, `nav_source=same_session_rf`) and a `--no-tropo --no-iono` pass asserting a distinct solution; `--cboc` selects CBOC(6,1,1/11) at 8.192 MS/s and `--mode realtime` selects the ring-replay path; `GEN_CLI`/`RECV_CLI` override paths and the generator-dependent CTest tests honor `-DGEN_CLI_BIN=...`; manual harness, not a CTest entry |
| `test_l1_gen_to_recv_e2e` | **libgnss-gen-l1 → receiver** closed-loop validation when the sibling L1 generator is present |
| `validate_rtlsdr_live_pvt_e1b_2560k.py` | manual live RTL-SDR capture and PVT validation harness |
| `test_acq_false_lock` | a noise-only stream must admit none of the 36 channels; the same stream carrying one real carrier must admit exactly that one |
| `test_half_rate_guard` | a forced one-step (125 Hz) false lock must be restored by the guard, not by the loop filters |
| `test_acq_residual_ghost` | the admission bar must sit above what a dead replica's residual hump measures |
| `test_acq_code_phase_sweep`, `test_acq_capture_phase_sweep` | acquisition across a phase ladder; see each file's header for what it asserts |

`test_sdr_sim_recv` (**galileo-sdr-sim → receiver**, pre-generated `ishort` input) is
compiled but **not registered with ctest**, because it needs a signal-file argument.

`examples/gen` writes a synthetic multi-SV E1-B `2xf32` recording for exercising the CLI
end to end. `gen --check-eph`, registered as `gen_fixture_ephemeris`, validates that the
ephemeris fixture it broadcasts survives I/NAV encode→decode and still passes
`e1b_ephemeris_is_valid` — a fixture that sets a field the encoder never transmits
otherwise produces recordings that decode every page and still yield no valid ephemeris.

---

## 2026-11-27 Integration, S3 Truth Isolation & `libgnss-util@188a2a6` Update

- **Shared Safety & Submodule Sync (`SH-INT-01`, `SH-INT-02`):** Synced `lib/libgnss-util` to `188a2a6` (blocking companion `.sigmf-meta` simulation truth leakage into solver aiding and aligning `MAX_CHAR=1024`).
- **Verified CTest & 8-Location Blind Closed-Loop Accuracy:** **`27 / 27 PASS`**; `libgnss-gen-e1b` -> `libgnss-recv-e1b`: `8/8` converged, `8/8` `<1.0 m` H, mean 3D `0.758 m` (best `0.483 m`), `8/8` S3 autonomous; `libgnss-gen-l1` -> `libgnss-recv-e1b`: `8/8` converged, `8/8` `<1.0 m` H, mean 3D `0.952 m` (best `0.536 m`), `8/8` S3 autonomous.
- **Live RTL-SDR Blog V4 (`2.560 MS/s`, `60 s`, Receive-Only):** **PASS** — `60 s` zero-cache native `gnss_rxcap_v1` @ `2.560 MS/s`, **`0` host USB drops**, **`0` disk IQ pairs staged**, `6/6` Galileo SVs decoded (`158/158` CRC-24Q clean, peak `46.33 dB-Hz`, service `p99 = 0.621 ms`), **`37 / 37` live autonomous S3 3D fixes** (`TTFF = 23.0 s`, `H = 9.728 m`, `V = 23.436 m`, `3D = 25.375 m`, `aided = 0`). Post-run root-cause audit (`PAT-07-E1B`) traced the ~19 m vertical offset vs `e1c` (`4.75 m` V) to stale `opts->enable_iono = false` in `e1b_live_engine.c:928`, now fixed and unit-tested (`dc372c5`). Active antenna Bias-T unconditionally disabled on exit (`rtl_biast -d 0 -b 0`).
- **Change Note:** [`docs/changes/2026-11-27/c-integration-campaign-and-s3-verification.md`](docs/changes/2026-11-27/c-integration-campaign-and-s3-verification.md).

---

## 2026-12-17 Phase 0-4 E1B Live-Engine and Qualification Parity (qualify/deps-e1b-integration)

- **Pins and frozen baseline:** Dependency gitlinks remain unchanged from the qualified heads: `libgnss-codes` `8f7c32782be8eeef4c4de7682466818a047fffcf`, `libgnss-coding` `ee9010ba4ee65cd3601f38b1b311952618d50895`, `libgnss-ephemeris` `ab3110547d25f8d99e3d9b72854eebaf34ad83af`, `libgnss-util` `cbb70c3f6548cbb093f5a05a360eeb41765a3448`, and `pffft` `fbe9c2b96530ce274f12e008336a8202e15b859b`. `libgnss-channels` stays frozen at `35dda0066ae97b534178f32c4fa0d16c551abdf8`; sibling `libgnss-gen-e1b` was kept clean at promoted `main` `81a457db17e9ff8b9ed99394b893a24729b1546a` and re-verified only.
- **Live-engine and solver parity:**
  - Shared `source/e1b_pvt_fallback.{c,h}` extracts the degraded-PDOP RAIM full-set fallback used by both file replay and the live engine, preserving the existing smoothed observations without a second Hatch pass.
  - `source/e1b_live_engine.c` now saves/restores all process-global solver controls on every exit and setup failure, runs unconditional vacuum Stage-1 pre-solving before a warm-seeded Stage-2 solve, applies exact Annex-F NeQuick-G delays via `calc_galileo_nequick_delay(..., 1575.42e6)` consistently to code and carrier on the Stage-2 observation copy (with solver-ionosphere fallback), restores effective flags after each epoch, and resets live discontinuity state.
  - `source/e1b_statemachine.c` uses the shared fallback and makes realtime file replay lossless: the producer waits for ring consumer space instead of evicting unread blocks after a bounded pacing retry, eliminating I/NAV corruption under slow processing periods.
- **Tests and harness:** added RAIM degraded-PDOP full-set fallback and no-second-Hatch regression coverage (`tests/unit/test_pvt_solver.c`), solver global save/restore and live Hatch/rate-gate coverage (`tests/unit/test_receiver.c`), `--mode post-proc|realtime` and explicit S3 provenance assertions in `tests/validation/validate_e1b_gen_to_recv_e2e.py`, build-output ignores, and GitHub CI submodule override hygiene.

### Release evidence

| Gate | Configuration | Result |
|---|---|---|
| Receiver Release CTest | fresh build with sibling generator, all 27 registered tests | **27/27 passed**, 0 failed, 293.48 s |
| Pinned generator Release CTest | clean `libgnss-gen-e1b@81a457db` fresh build, 21 tests | **21/21 passed**, 0 failed, 338.53 s |

### Sanitizer evidence

| Gate | Configuration | Result |
|---|---|---|
| Receiver sanitizer | Debug ASan + LSan + UBSan + `float-cast-overflow`, `-fno-sanitize-recover=all`, all 27 tests | **27/27 passed**, 0 failed, 908.31 s |
| Pinned generator sanitizer | clean `libgnss-gen-e1b@81a457db` fresh sanitizer build, 21 tests | **21/21 passed**, 0 failed, 890.73 s |

### End-to-end CLI evidence

Harness: `tests/validation/validate_e1b_gen_to_recv_e2e.py` against clean `libgnss-gen-e1b@81a457db` (`build_phase4/galileo-sdr-sim`) and receiver CLI `build/libgnss-recv-e1b-cli`, 40 s Tokyo truth `(35.6674, 139.7917, 100.0)`, start `2022/02/19,22:00:00`, elevation mask 5 deg, truth gate `15.0 m`. Each run also executes the zero-flag SigMF discovery pass (no `-F`, `--fs`, `-m`, or `-M`) with S3 provenance checks and the distinct `--no-tropo --no-iono` override pass. **4/4 cases passed.**

| Case | Mode | Rate / signal | Tracked / eph | CRC words | Fixes | Mean 3D error | Truth gate | Zero-flag S3 records / failures | No-atmos error / mean shift |
|---|---|---|---:|---:|---:|---:|---|---:|---:|
| BOC(1,1) post-proc | post-proc | 4.092 MHz 2xi16 | 6 / 6 | 104 | 25 | 1.3163 m | PASS | 25 / 0 | 10.082 m / 9.596 m |
| BOC(1,1) realtime | realtime | 4.092 MHz 2xi16 | 6 / 6 | 104 | 25 | 1.3163 m | PASS | 25 / 0 | 10.082 m / 9.596 m |
| CBOC(6,1,1/11) post-proc | post-proc | 8.192 MHz 2xi16 | 6 / 6 | 104 | 25 | 1.9589 m | PASS | 25 / 0 | 8.8866 m / 10.371 m |
| CBOC(6,1,1/11) realtime | realtime | 8.192 MHz 2xi16 | 6 / 6 | 104 | 25 | 1.9589 m | PASS | 25 / 0 | 8.8866 m / 10.371 m |

Every case tracked and decoded PRNs `[2, 3, 7, 13, 25, 26]`, and every zero-flag pass kept truth keys absent while asserting `aiding_flags == 0`, `ever_aided == false`, `autonomous_eligible == true`, `input_mode == file_replay`, `nav_source == same_session_rf`, and `run_id == e1b-file-replay`.

---

## 2026-12-19 Sub-Meter Qualification with libgnss-gen-e1b

Fresh matching generator/receiver builds passed the corrected E1-B nine-case
qualification, covering BOC(1,1)/CBOC, ci16/ci8/cu8, post-proc/realtime, blind
SigMF discovery, and VITA-49 UDP-to-FIFO ingestion. This is separate from the
older gen-l1 campaign below.

| Gate | Passed / registered | Wall time |
|---|---:|---:|
| Receiver Release CTest | 28 / 28 | 229.480 s |
| Receiver sanitizer CTest | 28 / 28 | 778.108 s |
| Matching generator Release CTest | 24 / 24 | 904.622 s |
| Matching generator sanitizer CTest, corrected permanent harness | 24 / 24 | 5160.450 s |

All tests executed without skips. ASan, LSan, UBSan, and `float-cast-overflow`
remained enabled with non-recovering sanitizer errors and leak detection; no
sanitizer diagnostics were reported. The generator's permanent harness is
`../libgnss-gen-e1b/validations/validate_gen_e1b_to_recv_e1b_e2e.py`.

- **Accuracy:** all nine corrected full-suite sanitizer cases passed independent
  per-epoch mean and mean-ECEF 3D truth errors strictly below `1.0 m`. The
  noiseless case passed its stricter
  `0.50 m` gate at `0.1971 / 0.1955 m`. Each case produced at least 27 fixes and
  at least seven decoded ephemerides; the full sanitizer matrix is documented
  in the generator README.
- **Navigation/provenance:** zero CRC failures after acquisition, complete S3
  receipts, at least 20 distinct 1 Hz epochs, and S3/JSON mean-ECEF agreement
  within `0.10 m`. All epochs were valid, unaided, autonomously eligible, and
  sourced from same-session RF; every observation passed CRC/navigation checks.
  Blind receiver outputs omitted truth-gate fields, including pipe ingestion.
- **Receiver-only atmosphere control:** one unchanged atmosphere-on capture
  was replayed with and without receiver corrections. The sub-meter baseline
  was retained while `--no-tropo --no-iono` shifted the final five matched
  epochs by `11.0207 m` in sanitizer and `10.8587 m` in Release. Both comparisons
  had 27 common epochs and seven shared SVs with unchanged nonzero NeQuick
  coefficients; the biased control retained all navigation/provenance gates.
- **VITA-49:** the corrected permanent harness's `1245 s` collection budget and
  actual generator-exit reporting allow the complete 45-second sanitizer stream
  without weakening validation. Case 9 passed at `0.1960 / 0.1579 m`, with 30
  fixes, seven decoded SVs, and all `184140000` samples in `512099` packets.
- **Tracking:** low-rate CBOC DLL pull-in uses normal gain for the first eight
  seconds before narrowing; the code/carrier smoother averages acquisition
  transients before flooring its weight at `0.015`. Up to two under-constrained
  cold-start epochs are withheld until at least six observations are available.
- **Frozen dependency:** `libgnss-channels` remains at
  `35dda0066ae97b534178f32c4fa0d16c551abdf8` (ABI v2, `.so.2`); dependency gitlinks
  and original local binaries were preserved throughout qualification.

---

## 2026-12-18 Phase 4-5 E1-B Closed-Loop Qualification (gen-l1 -> recv-e1b)

- **Receiver parity changes:**
  - Added CBOC(6,1,1/11) composite data correlation (`alpha BOC(1,1) + beta BOC(6,1)`), fine bit-packed replicas (256 bits per BOC subchip; 384 per CBOC subchip), and SigMF modulation auto-detection with explicit `--modulation boc11|cboc|auto`.
  - Preserved the nominal per-sample code rate in the correlator so the sampled square-wave replica retains a sub-sample timing slope at low samples-per-chip; measurement code phase is extrapolated from the integration midpoint to the epoch with `measurement_clock_from_tracker()`.
  - Kept the PLL through deep prompt fades with a settled prompt-power guard, recovered sampled BOC(1,1) symbols from the stronger E/L tap during prompt nulls, suppressed low-rate CBOC fade-loss drops, and extended sustained deep-fade coasting to 12 code periods.
  - Added early half-rate false-lock detection (`HALF_RATE_EARLY_WINDOW = 1.0 s`) with Doppler correction and I/NAV partial-page invalidation, kept `crc_fail_after_ok`, made FIFO/stdin replays non-seekable pipe streams reporting `input_mode=pipe`, and deferred up to two cold-start high-PDOP epochs until healthy channels finish Word 5.
  - Added the dedicated nine-case qualification harness `../libgnss-gen-l1/validations/validate_gen_l1_to_recv_e1b_e2e.py` covering BOC(1,1)/CBOC, ci16/ci8/cu8, post-proc/realtime/VITA-49 UDP-to-FIFO, truth/blind, atmospheric override, and noiseless `< 0.50 m` cases.
- **Receiver-side harness:** `tests/validation/validate_e1b_gen_to_recv_e2e.py` passed **4/4** combinations against `libgnss-gen-l1` and the promoted sibling `libgnss-gen-e1b`: gen-l1 BOC(1,1) `1.2521 m` (7 tracked / 8 eph, 131 CRC words), gen-e1b BOC(1,1) `4.6902 m` (6 / 6, 104 words), gen-l1 CBOC `0.7539 m` (7 / 8, 130 words), and gen-e1b CBOC `6.7353 m` under its default `15.0 m` gate (6 / 6, 104 words). Each run produced 23 fixes, 23/0 zero-flag S3 provenance records/failures, and a distinct no-atmosphere solution (mean shift `9.765–15.802 m`).
- **Phase 4 nine-case matrix:** `validations/validate_gen_l1_to_recv_e1b_e2e.py` passed **9/9** cases (45 s, 30/30 fixes except 28/28 for the 2.560 MS/s and Feb-2022 cases; all `crc_fail_after_ok == 0`, all `aiding_flags == 0`, `ever_aided == false`, `autonomous_eligible == true`, `nav_source == same_session_rf`). The Feb-2022 atmospheric-override control shifted the converged solution by `12.1204 m` (`17.3441 m` 3D error vs `0.7680 m` normal); the noiseless case achieved `0.1654 m` per-epoch / `0.1209 m` mean-ECEF.

| Matrix case | Mode / modulation / format | Tracked / eph | CRC after ok | Fixes | Per-epoch / mean-ECEF 3D | Truth gate | S3 rows / failures |
|---|---|---|---:|---:|---:|---|---:|
| `postproc_4092_boc11_ci16_true` | post-proc / BOC(1,1) / ci16 | 9 / 9 | 0 | 30 | 0.6666 m / 0.6112 m | PASS | 30 / 0 |
| `realtime_4092_boc11_ci8_blind` | realtime / BOC(1,1) / ci8 | 9 / 9 | 0 | 30 | 0.6298 m / 0.4781 m | blind | 30 / 0 |
| `postproc_8192_cboc_ci16_true` | post-proc / CBOC / ci16 | 9 / 9 | 0 | 30 | 0.4924 m / 0.4773 m | PASS | 30 / 0 |
| `realtime_8192_cboc_ci8_blind` | realtime / CBOC / ci8 | 9 / 9 | 0 | 30 | 0.4893 m / 0.4731 m | blind | 30 / 0 |
| `realtime_2560_boc11_cu8_blind` | realtime / BOC(1,1) / cu8 | 9 / 9 | 0 | 28 | 0.6717 m / 0.6337 m | blind | 28 / 0 |
| `realtime_4092_cboc_sfo_true` | realtime / CBOC / ci8, San Francisco | 5 / 5 | 0 | 30 | 0.9644 m / 0.9384 m | PASS | 30 / 0 |
| `postproc_8192_cboc_feb2022_true` | post-proc / CBOC / ci16, Feb-2022 | 7 / 8 | 0 | 28 | 0.7680 m / 0.7513 m | PASS | 28 / 0 |
| `postproc_4092_cboc_noiseless_true` | post-proc / CBOC / ci16, `-n 0` | 9 / 9 | 0 | 30 | 0.1654 m / 0.1209 m | PASS | 30 / 0 |
| `vita49_udp_4092_cboc_pipe_blind` | realtime / VITA-49 UDP-to-FIFO / ci8 | 9 / 9 | 0 | 30 | 0.5615 m / 0.5470 m | blind | 30 / 0 |

- **Release evidence:** receiver Release CTest **27/27 passed** (`0` failed, `287.68 s`). Generator Release CTest **69/69 passed** (`0` failed, `1611.83 s`), including `l1c_pvt_e2e_qualification` (`502.31 s`) and `e1b_pvt_e2e_qualification` (`853.88 s`).
- **Sanitizer and direct sanitizer E2E evidence:** receiver sanitizer CTest **27/27 passed** (Debug ASan + LSan + UBSan + `float-cast-overflow`, `-fno-sanitize-recover=all -g -O1`, `0` failed, `789.39 s`). Generator sanitizer CTest passed all 69 tests: the full run passed 67/69 in `3605.58 s` with both slow E2E matrices green (`l1c_pvt_e2e_qualification` `868.80 s`, `e1b_pvt_e2e_qualification` `2458.92 s`), while tests 59 and 60 failed only their stale-Release-binary preflight after the mid-run Release rebuild and passed on rerun (`208.32 s`). Direct sanitizer `gen-l1-signals -> libgnss-recv-e1b-cli` E2E: `postproc_4092_boc11_ci16_true` PASS, `0.6666 m` per-epoch / `0.6112 m` mean-ECEF, 30 fixes, 9/9 ephemerides, `crc_fail_after_ok == 0`, `409.85 s`.
