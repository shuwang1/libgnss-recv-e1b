# C Integration Campaign, Rev 2.2 S3 Verification & `libgnss-util@188a2a6` Sync (`2026-11-27`)

- **Date:** `2026-11-27`
- **Code Commit(s):** `dc372c5`
- **Submodule Pin:** `lib/libgnss-util` -> `188a2a6` (`1b435b5` code + `188a2a6` docs)

## Summary of Changes

- **Companion SigMF Truth Isolation (`SH-INT-01` / `DEFECT-INT-06`):** Synced `lib/libgnss-util` (`0e2b3da` / `188a2a6`), ensuring `gnss_cli_recv_apply_sigmf()` never leaks generator simulation ground truth (`start_location`, `truth_file`) from auto-discovered companion `.sigmf-meta` files into solver aiding arguments.
- **Uniform `MAX_CHAR=1024` Path Buffers (`SH-INT-02` / `DEFECT-INT-01`):** Aligned `lib/libgnss-util` (`1b435b5` / `188a2a6`) with uniform `1024`-byte path buffers across the core C fleet (`0` submodule skew).
- **Live Engine NeQuick-G Ionospheric Default Restored (`PAT-07-E1B`, `dc372c5`, `source/e1b_live_engine.c:928`):** Re-enabled `opts->enable_iono = true` in `e1b_live_opts_default()` (matching `include/e1b_live_engine.h:70` and sibling `libgnss-recv-e1c/source/e1c_live_engine.c:911` after `libgnss-util@6dd44a7` fixed NeQuick-G SFU→TECU scaling) and pinned `TEST_ASSERT_TRUE(opts.enable_iono)` in `tests/unit/test_rxcap_e1b.c`.
- **Direct Companion-SigMF Isolation Verification (`SH-INT-01`):** Direct non-symlink run on `LOC-01_gen-e1b_GAL-E1B_5000k_ci16.bin` with its companion `.sigmf-meta` present confirmed `10` fixes, `H = 0.5412 m`, `3D = 1.0467 m`, `aiding_flags = 0`, `ever_aided = 0`, `receipt_complete = true` (previously `aiding_flags = 4` before `SH-INT-01`).

## Verification

- **Unit & Integration CTest:** **`27 / 27 PASS`** (Release build).
- **8-Location Blind Closed-Loop Pairwise Integration (DOY 331 BRDC RINEX, `LOC-01`..`LOC-08`, zero SigMF aiding):**

| Test Pair ID | Signal | Generator | Conv | `<1m` 3D | `<1m` H | S3 Auto | Mean H (m) | Mean V (m) | Mean 3D (m) | Best 3D (m) |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `GENRECV-gen-e1b-recv-e1b-GAL-E1B-033` | GAL E1B | `libgnss-gen-e1b` | 8/8 | 6/8 | 8/8 | 8/8 | 0.536 | 0.463 | 0.758 | 0.483 |
| `GENRECV-gen-l1-recv-e1b-GAL-E1B-005` | GAL E1B | `libgnss-gen-l1` | 8/8 | 7/8 | 8/8 | 8/8 | 0.462 | 0.742 | 0.952 | 0.536 |

## Live RTL-SDR Blog V4 Zero-Cache Validation (`2026-11-27`, `2.560 MS/s`, Receive-Only)

- **Archival Capture:** `l1_e1_live_30s.cu8` (`153.6 MB`, `rms=(2.821, 2.827)`, `clip=0.0%`, `sha256=8d5a30f2d57b...`) at `1575.420 MHz`
- **Live Result:** **PASS** — `60 s` zero-cache native `gnss_rxcap_v1` @ `2.560 MS/s`, **`0` host USB drops**, **`0` disk IQ pairs staged**, `6/6` Galileo SVs decoded (`158/158` CRC-24Q clean, peak `46.33 dB-Hz`, service `p99 = 0.621 ms`), **`37 / 37` live autonomous S3 3D fixes** (`TTFF = 23.0 s`, `H = 9.728 m`, `V = 23.436 m`, `3D = 25.375 m`, `aided = 0`). Post-run root-cause audit (`PAT-07-E1B`) traced the ~19 m vertical offset vs `e1c` (`4.75 m` V) to stale `opts->enable_iono = false` in `e1b_live_engine.c:928`, now fixed and unit-tested (`dc372c5`). Active antenna Bias-T unconditionally disabled on exit (`rtl_biast -d 0 -b 0`).
