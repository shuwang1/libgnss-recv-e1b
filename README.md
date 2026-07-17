# libgnss-recv-e1b

A Galileo **E1-B** software receiver in C — a focused port of the Rust
[`gnss-rcv`](../gnss-rcv) receiver. It turns raw SDR IQ samples into per-satellite
**measurements and decoded ephemerides**: acquisition → tracking → I/NAV decode.
Positioning (the least-squares fix) is intentionally out of scope — the receiver
emits the measurements + ephemeris an external solver (e.g. RTKLIB) consumes.

```
IQ samples ──▶ Acquisition ──▶ Tracking ──▶ I/NAV decode ──▶ measurements
 (file)        (FFT search)   (FLL·PLL·DLL)  (Viterbi+CRC)     + ephemeris (JSON)
```

## Scope

Ported (Galileo E1-B only):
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
- **`libgnss-coding`** (submodule) — linked for CRC/coding utilities. (The 196-bit
  I/NAV CRC-24Q is bit-serial, so it is implemented directly in `gr_inav.c`.)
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
src/  gr_constants   scale/physical constants
      gr_bits        nav bit-field readers
      gr_signal      E1-B spreading replica (gencode_E1B + BOC(1,1))
      gr_dsp / gr_fft correlation, carrier mixing, PFFFT wrapper
      gr_recording   IQ file reader (sample formats)
      gr_channel     acquisition + tracking state machine
      gr_inav        I/NAV Viterbi/CRC/framing + ephemeris extraction
      gr_ephemeris   decoded ephemeris struct
      gr_receiver    top-level pipeline + JSON/human reporting
apps/ gnss-recv      CLI; gr_gen (synthetic generator); gr_*test (hermetic tests)
lib/  libgnss-codes, libgnss-coding (submodules), pffft (vendored)
```

## Tests

`make test` runs, with no recording required:
- `gr_selftest` — spreading code + bit-field primitives.
- `gr_inavtest` — FEC round-trip, interleaver, CRC, streaming decode under all
  carrier ambiguities, full ephemeris encode→decode.
- `gr_synthtest` — synthesize one E1-B SV, verify acquire + track + half-rate snap.
- `gr_e2etest` — synthesize an E1-B SV carrying a real I/NAV ephemeris and verify
  the full chain decodes a valid ephemeris.

`apps/gr_gen` writes a synthetic multi-SV E1-B `2xf32` recording for exercising
the CLI end to end.
