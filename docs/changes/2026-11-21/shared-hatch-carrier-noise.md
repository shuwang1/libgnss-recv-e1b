# Shared Hatch Carrier-Noise & `libgnss-util@ad14516` Harmonization

- **Date**: 2026-11-21
- **Run ID**: `20261121T175043Z`
- **Submodule update**: `lib/libgnss-util` -> `ad14516` (approved `[A + H]`)

## Summary
- Synced `lib/libgnss-util` to `ad14516`.
- Delegated local `source/carrier_noise.c` thermal-noise formula to shared `gnss_hatch_carrier_std_from_cn0()` (`hatch_filter.h`) eliminating duplicated PLL carrier-phase std math (BUG-UTIL-004).

## Verification
- Release CMake build & full CTest suite passed (100% pass).
