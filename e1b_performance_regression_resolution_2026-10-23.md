# E1B Performance Regression Resolution

**Date:** 2026-10-23  
**Status:** ✅ RESOLVED

## Summary

The E1B receiver test suite performance regression (5.3x slowdown) has been resolved. The root cause was a Debug build configuration, not acquisition code changes.

## Timeline

| Date | Event | Test Time | Build Type |
|------|-------|-----------|------------|
| 2026-10-21 | Baseline test | 325.6s | RelWithDebInfo |
| 2026-10-22 | Regression observed | 1718.39s | **Debug** |
| 2026-10-23 | Root cause fixed | 348.58s | RelWithDebInfo |

## Root Cause

The build was configured with `CMAKE_BUILD_TYPE=Debug` instead of `RelWithDebInfo`:

- **Debug build:** `-O0 -g` (no compiler optimizations)
- **RelWithDebInfo build:** `-O2 -g -DNDEBUG` (optimized with debug info)

The acquisition hot path performs FFT-based parallel code phase search across 480 Doppler bins × 9936 code samples (4.77M cells per dwell), which is extremely sensitive to compiler optimizations.

## Evidence

### Test Suite Results (2026-10-23, RelWithDebInfo)

```
100% tests passed, 0 tests failed out of 23
Total Test time (real) = 348.58 sec
```

**Individual test improvements:**
- `test_acq_false_lock`: 350.46s → 99.39s (3.5x faster)
- `test_acq_code_phase_sweep`: ~180s → 74.47s
- `test_acq_residual_ghost`: ~200s → 88.36s

### Acquisition Code Unchanged

Git diff between baseline and regression versions shows **no changes** to acquisition code:
- E1B receiver uses libgnss-util at commit `b9949da`
- Acquisition optimizations from commit `2e68681` (2026-10-16) were present in both baseline and regression tests
- The optimizations include:
  - Fused carrier mixing and correlation in `acquisition_fine.c`
  - Pre-computed sqrtf weights in `acquisition_proc_compute_dual_channel.c`

## Resolution

Reconfigured the build with the correct optimization level:

```bash
cd /home/shu/Documents/gnss-implementations/libgnss-recv-e1b
rm -rf build
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest -L e1b
```

Result: 23/23 tests pass in 348.58s (vs 325.6s baseline, within normal variance).

## Lesson Learned

When investigating sudden performance regressions in C/C++ receiver tests:

1. **Check build configuration first:** `grep CMAKE_BUILD_TYPE build/CMakeCache.txt`
2. **Debug builds persist in cache:** A previous `cmake -B build -DCMAKE_BUILD_TYPE=Debug` invocation remains until explicitly reconfigured
3. **Acquisition tests are optimization-sensitive:** The 4.77M cell search grid amplifies any performance degradation

## Files Modified

- `build/CMakeCache.txt` — Reconfigured with `CMAKE_BUILD_TYPE=RelWithDebInfo`

## Verification

Full test suite completed successfully:
- 23/23 tests pass
- Total time: 348.58s (within 7% of 325.6s baseline)
- All acquisition tests complete in expected time ranges
- No functional regressions detected
