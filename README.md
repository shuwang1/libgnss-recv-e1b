# libgnss-recv-e1b

[![CI](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/ci.yml/badge.svg)](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/ci.yml)[![Dependabot Updates](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/dependabot/dependabot-updates/badge.svg)](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/dependabot/dependabot-updates)[![Documentation](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/docs.yml/badge.svg)](https://github.com/shuwang1/libgnss-recv-e1b/actions/workflows/docs.yml)

A Galileo **E1-B** software receiver in C, it turns raw SDR IQ samples into per-satellite
**measurements and decoded ephemerides**: acquisition → tracking → I/NAV decode.
Positioning (the least-squares fix) is intentionally out of scope — the receiver
emits the measurements + ephemeris an external solver (e.g. RTKLIB) consumes.

```
IQ samples ──▶ Acquisition ──▶ Tracking ──▶ I/NAV decode ──▶ measurements
 (file)        (FFT search)   (FLL·PLL·DLL)  (Viterbi+CRC)     + ephemeris (JSON)
```

## Scope

Galileo E1-B only:
- **Acquisition** — FFT code-phase × Doppler search (BOC(1,1) replica), CN0 estimate.
- **Tracking** — carrier FLL + Costas PLL, code DLL with a PI rate-trim integrator,
  carrier-aided code loop, and the Galileo **half-symbol-rate false-lock monitor**.
- **I/NAV decode** — page-part sync (resolving the Costas 180° and half-rate (−1)ⁿ
  ambiguities) → 30×8 de-interleave → K=7 rate-1/2 Viterbi → CRC-24Q → word types
  1–5 → ephemeris + GST transmit-time anchor.
- **Output** — per-SV `(trk_phase, code_off, doppler, cn0, carrier_cyc)` measurements,
  decoded ephemeris and a GST `t_tx`, as JSON or a human table.

Not ported (present in the Rust original): GPS/QZSS L1 C/A, SBAS, OSNMA, the
position solver, the egui UI, plotting, RINEX I/O, live rtl-sdr, and the
PocketSDR RAW16 image-reject input path.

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

Run the hermetic test suite (no recording file needed):

```sh
cd build && ctest --output-on-failure
```

## Usage

```sh
build/main-cli -f <recording> -t <fmt> --fs <hz> [--fi <hz>] [options]
```

| option | meaning |
|---|---|
| `-t` | `2xf32`, `2xi16`, `2xi16-be`, `2xi8`, `rtlsdr-file`, `i8`, `4bit`, `2bit`, `1bit` |
| `--fs` / `--fi` | sample rate / intermediate frequency (K/M/G suffix ok) |
| `--sats a,b,c` | restrict to these Galileo PRNs (default 1–36) |
| `--invert` | recording spectrum is inverted (high-side LO) |
| `-x` | stop once every requested PRN has a valid ephemeris |
| `--json <path>` | write the machine-readable summary (`-` = stdout) |
| `-v` | per-SV LOCK/LOST/TRCK logging to stderr |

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
  unit/              Unity unit tests (9 files, 72 tests)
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

### Unit tests (`tests/unit/`, Unity framework)

| test | tests | covers |
|---|---|---|
| `test_bits` | 7 | `e1b_getbitu`, `e1b_getbits`, `e1b_getbitu2`, `e1b_getbits2`, `e1b_setbitu`, `e1b_xor_bits` |
| `test_signal` | 2 | BOC(1,1) code bipolarity, DC balance, autocorrelation peak |
| `test_dsp` | 13 | complex arithmetic, norm, correlate, max_with_idx, doppler_shift |
| `test_fft` | 6 | next_pow2, impulse/random round-trip, Parseval, aligned alloc |
| `test_ephemeris` | 9 | init, page popcount, is_valid acceptance/rejection paths |
| `test_inav` | 12 | CRC-24Q, conv encoder, interleaver, Viterbi (clean + error correction), encode/decode round-trip |
| `test_recording` | 6 | format parsing, name round-trip, 2xi16/2xf32 file read, missing-file error |
| `test_channel` | 12 | init/free lifecycle, PRN validation, code_sp rounding, state machine (idle→acq→idle backoff), signal params, nav init |
| `test_logger` | 11 | init, level filtering, sim time, file mirroring, semantic macros, gnss_log callback/level/userdata |
| `test_receiver` | 6 | init/free lifecycle, missing file, multi-PRN, config propagation, code_sp consistency, tiny-file run |

### Integration tests (`tests/validation/`)

| test | description |
|---|---|
| `test_gen_recv` | **libgnss-gen-e1b → receiver**: generator's I/NAV encoder + PHY synthesizer → receiver's full decode chain. Built automatically when `../libgnss-gen-e1b` is present. |
| `test_sdr_sim_recv` | **galileo-sdr-sim → receiver**: reads a pre-generated `ishort` file and runs the receiver's full pipeline. Requires a signal file argument. |

`examples/gen` writes a synthetic multi-SV E1-B `2xf32` recording for exercising
the CLI end to end.
