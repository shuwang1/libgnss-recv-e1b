# Installation & Build

## Prerequisites

- **C11 compiler** — GCC ≥ 9 or Clang ≥ 10 (with `-std=gnu11` support)
- **CMake** ≥ 3.10
- **libm** — standard math library (included with GCC/Clang)
- **Git** — for cloning submodules

No other system libraries are required. All dependencies are vendored under `lib/`.

## Quick start

```sh
git clone --recurse-submodules <repo-url>
cd libgnss-recv-e1b
cmake -B build
cmake --build build -j$(nproc)
```

If you cloned without `--recurse-submodules`:

```sh
git submodule update --init --recursive
```

## Build options

| Option | Default | Description |
|---|---|---|
| `CMAKE_BUILD_TYPE` | `RelWithDebInfo` | `Debug`, `Release`, `RelWithDebInfo`, `MinSizeRel` |
| `FLOAT_CARR_PHASE` | `OFF` | Use floating-point carrier phase (higher precision, more compute) |
| `ENABLE_COVERAGE` | `OFF` | Add `--coverage` flags for gcov/lcov reporting |

Example with options:

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DENABLE_COVERAGE=ON
cmake --build build
```

## Running tests

All hermetic tests (no recording file needed):

```sh
cd build && ctest --output-on-failure
```

Run a specific test:

```sh
ctest -R test_inav --output-on-failure    # unit test
ctest -R e2etest --output-on-failure     # hermetic end-to-end
ctest -R test_gen_recv --output-on-failure  # integration (needs ../libgnss-gen-e1b)
```

### Integration tests

**`test_gen_recv`** — built automatically when the
[libgnss-gen-e1b](../libgnss-gen-e1b) signal generator is present at
`../libgnss-gen-e1b`. No additional setup needed.

**`test_sdr_sim_recv`** — reads a pre-generated `ishort` IQ file from the
[galileo-sdr-sim](../galileo-sdr-sim) generator. Generate the signal first:

```sh
cd ../galileo-sdr-sim
cmake -B build -DCMAKE_MODULE_PATH="${PWD}/stub"   # UHD stub for file-only mode
cmake --build build
./build/usrp_galileo -e rinex_files/20feb2022.rnx \
    -o /tmp/galileo_test.ishort \
    -l 48.856,2.352,100 -t 2022/02/20,08:00:00 \
    -d 120 -U 1 -b 1

cd ../libgnss-recv-e1b
./build/test_sdr_sim_recv /tmp/galileo_test.ishort 9,31
```

## Build artifacts

| Artifact | Description |
|---|---|
| `build/liblibgnss-recv-e1b-core.a` | Static receiver library |
| `build/main-cli` | Command-line receiver application |
| `build/gen` | Synthetic E1-B recording generator |
| `build/test_*` | Unit and integration test executables |
| `build/selftest`, `inavtest`, `synthtest`, `e2etest` | Hermetic test executables |

## Vendored libraries

All under `lib/` as git submodules or vendored source:

| Library | Purpose |
|---|---|
| `libgnss-codes` | Galileo E1-B/E1C PRN code generation (`gencode_E1B`) |
| `libgnss-coding` | CRC-24Q (table-driven + bit-serial), Hamming, BCH, LDPC |
| `pffft` | FFT engine for acquisition (complex, power-of-two sizes) |
| `log` | Minimal leveled logging |
| `unity` | ThrowTheSwitch Unity unit test framework |

## Troubleshooting

**Submodule checkout errors** — run `git submodule update --init --recursive`
from the repo root.

**`test_gen_recv` not built** — the CMake guard checks for
`../libgnss-gen-e1b/source/mac/inav-msg.c`. Clone the generator repo as a
sibling directory.

**CTest failures on `test_sdr_sim_recv`** — this test requires a signal file
argument and is not registered with CTest. Run it manually (see above).
