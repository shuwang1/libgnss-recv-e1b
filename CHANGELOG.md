# Changelog — libgnss-recv-e1b

## 2026-12-16 — E1-B generator/receiver integration and dependency alignment

- **When:** 2026-12-16
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`, commit `1d37daf`
  - `lib/libgnss-codes` gitlink `42510bad8b9e8972d79ff9a8fb262a8197f39da1` -> `8f7c32782be8eeef4c4de7682466818a047fffcf`
  - `lib/libgnss-ephemeris` gitlink `a0627226e79be2a6d576cc08248af5c6d240ec43` -> `ab3110547d25f8d99e3d9b72854eebaf34ad83af`
  - `lib/libgnss-util` gitlink `188a2a67fa4efbd874f32e1800cf98574d2f61a9` -> `cbb70c3f6548cbb093f5a05a360eeb41765a3448`
  - `source/e1b_statemachine.c`
  - `tests/unit/test_receiver.c`
  - `tests/validation/test_e1b_gen_to_recv_e2e.c` (removed)
  - `tests/validation/validate_e1b_gen_to_recv_e2e.py`
  - `README.md`
  - `CHANGELOG.md`
- **Who:** Shu Wang
- **What:** Aligned the receiver submodules with the promoted
  `libgnss-gen-e1b@81a457db17e9ff8b9ed99394b893a24729b1546a` dependency line
  (including sanitized `libgnss-codes@8f7c32782be8eeef4c4de7682466818a047fffcf`
  and `libgnss-channels@35dda0066ae97b534178f32c4fa0d16c551abdf8`). Enabled
  simplified Saastamoinen tropospheric correction in the file-replay receiver
  alongside NeQuick-G ionospheric correction so PVT matches the generator's
  atmospheric delay model and live-engine configuration; without it, the
  low-elevation PRN residual tripped RAIM false-exclusion and corrupted the
  40 s explicit-truth solution (137.87 m). Added a unit regression asserting
  receiver initialization enables tropospheric correction and replaced the
  obsolete unregistered in-process E2E C test with a CLI harness that
  validates the promoted generator CLI -> receiver CLI path including the
  truth gate. Verified a fresh Release build (`27/27` CTest targets) and a
  fresh sanitizer build (ASan + LSan + UBSan + float-cast-overflow, `27/27`
  CTest targets) plus 40 s generator-to-receiver validation against the
  promoted
  `libgnss-gen-e1b@81a457db17e9ff8b9ed99394b893a24729b1546a` CLI: explicit
  truth run passed with `9.2441 m` 3D error (`25` fixes, `6/6` visible PRNs
  tracked with valid ephemerides, `95` CRC-valid words); zero-flag run
  produced `25` fixes with `6/6` tracked/valid PRNs and `95` CRC-valid words
  without emitting a truth gate. Also exercised the new CLI validation
  harness at 20 s (`6/6` tracked/valid PRNs, `5` fixes, `37.1688 m` truth
  error, gate PASS).
