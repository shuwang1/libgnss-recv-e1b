# QWEN.md — Project Context for Qwen Code

## What this project is

A Galileo E1-B software GNSS receiver in C11. It reads raw IQ samples from an
SDR recording file and outputs per-satellite measurements + decoded broadcast
ephemerides. No position solve — the output feeds an external solver (RTKLIB).

Pipeline: IQ file → acquisition (FFT) → tracking (FLL/PLL/DLL) → I/NAV decode
(Viterbi + CRC-24Q) → ephemeris + GST time anchor → JSON/human report.

## Build system

CMake ≥ 3.10, C11 (gnu11). All deps vendored under `lib/` as submodules.

```sh
cmake -B build && cmake --build build
cd build && ctest --output-on-failure
```

No Makefile — use CMake directly.

## Directory layout

- `include/` — public headers (one `.h` per module)
- `source/` — implementations (one `.c` per header)
- `examples/` — CLI app (`main-cli.c`) + hermetic test programs
- `tests/unit/` — Unity unit tests (12 files, auto-discovered by CMake glob)
- `tests/validation/` — integration tests (generator → receiver)
- `lib/` — vendored deps: libgnss-codes, libgnss-coding, pffft, log, unity

## Key conventions

- **Prefix**: all public symbols use `e1b_` (e.g. `e1b_channel_t`, `e1b_inav_feed`).
- **Constants**: `E1B_` prefix, ICD LSB scales via `E1B_P2(n)` = 2⁻ⁿ.
- **Semicircles**: `E1B_SC2RAD = 3.1415926535898` (truncated pi per Galileo ICD — do NOT "fix" to M_PI).
- **Complex samples**: `e1b_cf_t {float re, im}`, layout-compatible with PFFFT.
- **I/NAV CRC**: bit-serial CRC-24Q (poly 0x864CFB) in `inav.c` — the 196-bit page is not byte-aligned, so the table-driven `calc_crc24q` from libgnss-coding does not apply directly.
- **Tests**: Unity framework, `setUp`/`tearDown` stubs required, no double-precision assertions (Unity built without `UNITY_INCLUDE_DOUBLE` — use `TEST_ASSERT_TRUE(fabs(a-b) < tol)` for doubles).

## Sibling repos (integration test partners)

- `../libgnss-gen-e1b` — E1-B signal generator (MAC + PHY). When present, CMake auto-builds `test_gen_recv`.
- `../galileo-sdr-sim` — C++ SDR simulator. Produces `ishort` files read by `test_sdr_sim_recv`.

## Testing

```sh
cd build && ctest --output-on-failure     # 23 tests: 12 unit + 6 integration + 5 acquisition sweeps
```

New unit tests: drop a `test_*.c` file in `tests/unit/` — CMake globs it automatically.

## Things to know

- `source/coding/` contains standalone FEC reference code (Viterbi, Hamming) that is NOT compiled into the core library (the CMake glob `source/*.c` is non-recursive). The actual Viterbi decoder used by the receiver is self-contained in `inav.c`.
- The receiver's I/NAV decoder handles 4 carrier ambiguities: polarity (Costas 180°) × half-rate ((−1)ⁿ). The half-rate false-lock monitor in `channel.c` corrects ±125 Hz steps.
- `e1b_max_with_idx` initializes max=0 — it finds the maximum of positive values only.
- The `recording.c` reader normalizes integer formats to float: int16 divides by 32767, int8 by 127.
