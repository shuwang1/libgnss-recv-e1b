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
- **`pffft`** (vendored source) — the FFT for acquisition.

## Build

```sh
git submodule update --init --recursive   # first time
make            # builds build/gnss-recv and the test apps
make test       # runs the hermetic tests (no recording needed)
```

## Usage

```sh
build/gnss-recv -f <recording> -t <fmt> --fs <hz> [--fi <hz>] [options]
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
build/gnss-recv -f capture.2xi16 -t 2xi16 --fs 10M --fi 420K --sats 1,4,9,11,19 -x --json -
```

## Layout

```
inc/                 public headers (reserved)
src/  constants   scale/physical constants
      bits        nav bit-field readers
      signal      E1-B spreading replica (gencode_E1B + BOC(1,1))
      dsp / fft correlation, carrier mixing, PFFFT wrapper
      recording   IQ file reader (sample formats)
      channel     acquisition + tracking state machine
      inav        I/NAV Viterbi/CRC/framing + ephemeris extraction
      ephemeris   decoded ephemeris struct
      receiver    top-level pipeline + JSON/human reporting
apps/ gnss-recv      CLI; gen (synthetic generator); *test (hermetic tests)
lib/  libgnss-codes, libgnss-coding (submodules), pffft (vendored)
```

## Tests

`make test` runs, with no recording required:
- `selftest` — spreading code + bit-field primitives.
- `inavtest` — FEC round-trip, interleaver, CRC, streaming decode under all
  carrier ambiguities, full ephemeris encode→decode.
- `synthtest` — synthesize one E1-B SV, verify acquire + track + half-rate snap.
- `e2etest` — synthesize an E1-B SV carrying a real I/NAV ephemeris and verify
  the full chain decodes a valid ephemeris.
- `test_gen_recv` — **integration test** with the
  [libgnss-gen-e1b](../libgnss-gen-e1b) signal generator: the generator's
  I/NAV encoder (FEC, interleaving, CRC-24Q) produces navigation pages, its
  PHY synthesizes BOC(1,1) IQ samples with Doppler and AWGN, and this
  receiver's full acquisition → tracking → I/NAV decode chain recovers a
  valid ephemeris. Built automatically when the generator repo is present
  at `../libgnss-gen-e1b`.

`apps/gen` writes a synthetic multi-SV E1-B `2xf32` recording for exercising
the CLI end to end.
