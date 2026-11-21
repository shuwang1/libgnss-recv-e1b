# Fix Galileo E1-B 4 ms Code Wrap, Monotonic Hatch Clock & BGD Convention (2026-11-21)

## Root Causes (Sibling Parity with `BUG-E1C-001/002/003`)

1. **Inverted `num_tx_codes` sign and I/NAV symbol framing on 4 ms code-period wrap (`source/phy/tracking.c`)**:
   - On repeat periods (`code_off_sec >= code_sec`, `wrap_dir < 0`), `num_tx_codes` incremented (`+= 1.0`) instead of decrementing (`-= 1.0`), corrupting transmit-time alignment on wrap boundaries.
   - Repeat periods fed duplicate symbols to `e1b_inav_feed()`, while skipped periods (`wrap_dir > 0`) omitted an erasure symbol (`0.0`).
   - **Fix**: Corrected `num_tx_codes -= 1.0` on repeat periods (`+= 1.0` on skip), suppressed duplicate `e1b_inav_feed` on `wrap_dir < 0`, and inserted `0.0` erasure on `wrap_dir > 0` inside `if (prompt_count > 0)`.

2. **Per-epoch `t_rx = max(t_tx) + 0.079` Hatch CMC contamination (`source/e1b_statemachine.c`)**:
   - Re-anchoring `t_rx` every 1 Hz epoch injected the closest satellite's range rate into every channel's `Δpr` while `carrier_phase_cycles` tracked each satellite's true Doppler, tripping Hatch Gate 3 and adding vertical scatter.
   - **Fix**: Anchored `rx_clock_offset_s = (tow_ref + 0.079) - ts` once and advanced `t_rx = rx_clock_offset_s + ts` monotonically (re-anchoring only if `|drift| > 0.5 s`).

3. **Galileo BGD double-correction (`source/e1b_statemachine.c`)**:
   - Removed spurious `sv_tgd = tgd[0] - tgd[1]` override; `predict_galileo_satellite_position()` already applies Galileo OS SIS ICD v2.1 §5.1.5 `BGD(E1, E5b) = tgd[1]`. Set `sv_tgd = 0.0`.

## Verification

- Release CTest: **23/23 fast+core PASS** (and full 26/26 CTest suite verified).
- ASan+UBSan (`-fsanitize=address,undefined`): **23/23 PASS** (`0` memory errors).
- 2-Way 8-Coordinate Integration (60 s, 5.0 MS/s, `ci8`):
  - `libgnss-gen-e1b -> libgnss-recv-e1b`: **8/8 PASS** (`0.350–0.990 m` 3D; `C6: 1.110 m -> 0.707 m`, `C8: 1.017 m -> 0.650 m`).
  - `libgnss-gen-l1 -> libgnss-recv-e1b`: **8/8 PASS** (all `< 1.0 m` 3D & 2D).
