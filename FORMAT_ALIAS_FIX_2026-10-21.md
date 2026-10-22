# Format String Alias Fix — 2026-10-21

## Error Description

The E1B receiver CLI advertised support for `cu8`, `ci16`, `ci8`, and `cf32` format strings in the shared help text (from `libgnss-util/gnss_cli.c`), but the E1B-specific format parser `e1b_iq_format_from_str()` did not recognize these aliases.

**Symptom:** Running `main-cli -F cu8` produced:
```
unknown -F format
```

**Root Cause:** The format parser only accepted the long-form names (`rtlsdr-file`, `2xi16`, `2xi8`, `2xf32`) but not the short aliases (`cu8`, `ci16`, `ci8`, `cf32`) that the shared CLI help text advertised.

## Cross-Repository Analysis

Checked all sibling `libgnss-recv-*` repos:

| Receiver | Status | Notes |
|----------|--------|-------|
| **libgnss-recv-e1b** | **FIXED** | Added cu8/ci16/ci8/cf32 aliases |
| **libgnss-recv-e1c** | **FIXED** | Added cu8/ci16/ci8/cf32 aliases |
| libgnss-recv-b1i | OK | Has own parser, already accepts `cu8` |
| libgnss-recv-g1 | OK | Has own parser, already accepts `cu8` |
| libgnss-recv-l1ca | OK | Uses C++ yaml config, different architecture |

## Fix Applied

### Files Modified

1. **source/recording.c** — Added format string aliases:
   - `cu8` → `E1B_IQ_RTLSDR` (same as `rtlsdr-file`)
   - `ci16` → `E1B_IQ_2XI16` (same as `2xi16`)
   - `ci8` → `E1B_IQ_2XI8` (same as `2xi8`)
   - `cf32` → `E1B_IQ_2XF32` (same as `2xf32`)

2. **tests/unit/test_recording.c** — Added test coverage for all four aliases

### Test Results

```
6 Tests 0 Failures 0 Ignored
OK
```

All existing tests continue to pass, new alias tests pass.

## Verification

Live RTL-SDR capture (GPS L1, 2.560 MS/s, cu8 format) now accepted by E1B receiver:
```
file: live_gps_l1_30s.cu8  rtlsdr-file  fs=2.560MHz fi=0.000MHz  30.0 s  36 PRNs
```

## Impact

- **Backward compatible:** All existing format strings continue to work
- **User-facing:** CLI now matches help text documentation
- **RTL-SDR workflow:** Users can now use `-F cu8` (standard SigMF name) instead of `-F rtlsdr-file`
