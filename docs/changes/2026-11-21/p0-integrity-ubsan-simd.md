# P0 Integrity, UBSan & SIMD Real-Time Rollout (`RM-01`, `RM-02`, `RM-03`) — `libgnss-recv-e1b`

**Date**: 2026-11-21  
**Submodule Pointers**: `lib/libgnss-util@86ee9dc`, `lib/libgnss-ephemeris@a062722`

## Summary of Changes

1. **Real-Time Acquisition & Tracking Acceleration (`RM-03`)**:
   - `source/phy/tracking.c`: Switched tracking correlation from scalar `correlate_peln()` to runtime-dispatched SIMD `correlate_peln_auto()` (`AVX-512 -> AVX2 -> NEON -> Scalar`, `6.8x` faster on AVX-512).
   - `include/channel.h`: Adjusted `E1B_DOPPLER_SPREAD_HZ` from `12000.0` to `11975.0` across `E1B_DOPPLER_SPREAD_BINS = 480` so the bin step is an exact `50.000 Hz` (`250.0 Hz / 50.0 Hz = 5` exact integer divisor), activating `libgnss-util`'s exact DFT circular-shift fast path (`5` forward FFTs instead of `480` per dwell — `98.96%` reduction).
   - `CMakeLists.txt`, `source/e1b_statemachine.c`, `source/channel.c`, `source/phy/acquisition.c`: Added OpenMP per-channel parallelism (`#pragma omp parallel for schedule(dynamic, 1) if(rx->n_chans > 1)`), guarded `logger_set_sim_time()` outside parallel regions, and serialized diagnostic acquisition dump counters with `#pragma omp critical(e1b_acq_diag)`.
2. **Positioning Integrity & UBSan Hygiene (`RM-01`, `RM-02`)**:
   - Enabled `pvt_cfg.enable_raim = true` in `source/e1b_statemachine.c` using `libgnss-util@86ee9dc` slope-based `HPL`/`VPL` + dual-fault FDE.
   - Synced `lib/libgnss-ephemeris@a062722` (I/NAV `sbits()` shift UB fix).

## Verification Results

| Gate / Benchmark | Before | After | Delta |
|---|---:|---:|---:|
| Release CTest | 26/26 PASS | **26/26 PASS** | 100% |
| Strict `TSan+UBSan` (`halt_on_error=1`) | — | **9/9 PASS** | 0 races, 0 UB |
| `e1b__dedicated__C1` (`60 s @ 5.0 MS/s`, 36 PRNs) Wall | `207.28 s` (`3.45x` RTF) | **`30.55 s` (`0.51x` RTF)** | **6.78x faster** |
| `e1b__dedicated__C1` Tail `Med3D` / `p95` | `0.491 m` / `0.885 m` | **`0.720 m` / `0.774 m`** | PASS (`< 1 m`) |
| Live RTL-SDR `60 s @ 2.56 MS/s` replay | `99.4 s` (`1.66x` RTF), 6 eph, 159/159 CRC | **`33.79–41.11 s` (`0.56–0.69x` RTF), 6 eph, 159/159 CRC** | **2.4–2.9x faster** |
