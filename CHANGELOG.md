# Changelog — libgnss-recv-e1b

## 2026-12-23 — Record RAIM FDE fallback promotion and main reconciliation

- **When:** 2026-12-23 (documents events from 2026-12-16 through 2026-12-22)
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`
  - `CHANGELOG.md` (documentation only; no source, CI, or pin changes)
- **Who:** Shu Wang
- **What:** Closes the CHANGELOG gap around commit `7b146b73`
  (`fix(e1b): fall back when RAIM FDE selects degraded geometry`, 2026-12-16)
  and records the multi-remote reconciliation that followed.
  - `7b146b73` (`source/e1b_statemachine.c`, +40 lines): when Min-WSSE RAIM FDE
    excludes satellites and the excluded subset's PDOP is worse than
    `1.5x` the all-in-view solve, re-solve without exclusions on the
    Hatch-smoothed observations (reusing each channel's `smoothed_pr`/
    `smoothed_var` at the same epoch — no second Hatch pass, `enable_raim=false`,
    detached hatch bank). The inline fallback was later refactored into
    `source/e1b_pvt_fallback.c` (2026-12-17 entry) and is regression-tested in
    `tests/unit/test_pvt_solver.c` (degraded-PDOP full-set fallback and
    no-second-Hatch assertions).
  - Promotion: `9df8441c` was merged into Bitbucket `origin/main` (`c9fd2c32`)
    and GitHub `main` (`0862f4fb`) mid-remediation; `7b146b73` was subsequently
    promoted to main via `81661b9a` ("Merge qualified E1-B sub-meter
    integration into main", 2026-12-19).
  - Reconciliation: the earlier three-way split (Bitbucket `c9fd2c32` /
    GitHub `0862f4fb` / GitLab `f944f337`) is resolved — all mains now form a
    single fast-forward lineage ending at `4bdcdd4` (local, GitHub, GitLab),
    which additionally carries the E2E harness CI step and the Pages artifact
    deploy (see `docs/changes/2026-12-23/ci-e2e-harness-and-pages-deploy.md`).
  - The CI standalone-test floor is now `MIN_TESTS=24` (raised from 23: the four
    generator-dependent tests require the `libgnss-gen-e1b` sibling and are not
    registered on a standalone CI checkout).
- **Boundary:** Local commit only; no remote push or promotion performed with
  this entry.

## 2026-12-17 — Remove Bitbucket Pipelines from main

- **When:** 2026-12-17
- **Where:** `libgnss-recv-e1b` branch `main`
  - `bitbucket-pipelines.yml` (removed)
  - `CHANGELOG.md`
- **Who:** Shu Wang
- **What:** Removed `bitbucket-pipelines.yml` from `main` so Bitbucket no
  longer runs its own pipeline configuration; CI remains on the self-hosted
  GitHub Actions runner.

## 2026-12-18 — Phase 4-5 E1-B closed-loop qualification

- **When:** 2026-12-18
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`
  - Pins unchanged and frozen: `libgnss-codes` `8f7c3278`, `libgnss-coding` `ee9010ba`, `libgnss-ephemeris` `ab311054`, `libgnss-util` `cbb70c3f`, `pffft` `fbe9c2b9`; `libgnss-channels` remains `35dda006`.
  - `source/channel.c`, `include/channel.h`: CBOC data replica split into BOC(1,1) and BOC(6,1) tables with 384-bit/subchip resolution, modulation-aware initialization, and cleanup.
  - `source/phy/tracking.c`: composite alpha/beta CBOC correlation, scaled early/late spacing, nominal-rate correlator with epoch code-phase extrapolation (`measurement_clock_from_tracker`), weak-prompt PLL hold with sustained 12-period deep-fade coasting, E/L symbol recovery on sampled BOC(1,1) prompt nulls, low-rate CBOC fade-loss suppression, and early half-rate consistency correction that invalidates an affected I/NAV page part.
  - `source/e1b_statemachine.c`, `source/pvt_engine.c`, `source/receiver_output.c`, `include/inav.h`, `source/mac/inav.c`: cold-start high-PDOP deferral, 2x code-variance weighting, `crc_fail_after_ok`, and true pipe-mode provenance.
  - `examples/main-cli.c`, `include/receiver.h`, `include/recording.h`, `source/recording.c`: `--modulation`, SigMF auto-detection, and non-seekable pipe handling.
  - `tests/unit/test_inav.c`, `tests/unit/test_pvt_engine.c`, `tests/unit/test_recording.c`, `tests/validation/validate_e1b_gen_to_recv_e2e.py`: regressions for the new counters, pipe provenance, FIFO streaming, and `--mode`/S3 validation.
- **Who:** Shu Wang
- **What:** Qualified the upgraded receiver against `libgnss-gen-l1` across the Phase 4 nine-case matrix, fixed early half-rate false-lock and sustained-fade tracking regressions, and recorded Phase 5 Release/sanitizer evidence in `README.md`.
- **Results:** Phase 4 nine-case matrix `9/9` passed with `0.1654–0.9644 m` per-epoch mean 3D error and `0.1209–0.9384 m` mean-ECEF error, 5–9 tracked/decoded PRNs, 28–30 fixes, `0` CRC failures after first valid word, and clean zero-flag S3 provenance; Feb-2022 atmospheric override shifted the converged solution by `12.1204 m` (`17.3441 m` 3D error vs `0.7680 m` normal). Receiver-side harness `4/4` passed (`0.7539–6.7353 m`, 23 fixes each, S3 failures `0`). Receiver Release CTest `27/27` (`287.68 s`); generator Release CTest `69/69` (`1611.83 s`); receiver sanitizer CTest `27/27` (`789.39 s`); generator sanitizer full run `67/69` (`3605.58 s`, tests 59–60 stale-preflight rerun `208.32 s` passed); direct sanitizer E2E `0.6666 m` per-epoch / `0.6112 m` mean-ECEF (`409.85 s`).
- **Boundary:** Local commit only; no remote push, merge, or promotion to `main`.

## 2026-12-17 — Remove Bitbucket Pipelines from qualification branch

- **When:** 2026-12-17
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`
  - `bitbucket-pipelines.yml` (removed)
  - `CHANGELOG.md`
- **Who:** Shu Wang
- **What:** Removed `bitbucket-pipelines.yml` from the qualification branch so
  Bitbucket no longer runs its own pipeline configuration; CI remains on the
  self-hosted GitHub Actions runner.

## 2026-12-17 — Phase 0-4 E1B live-engine and qualification parity

- **When:** 2026-12-17
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`
  - Pins frozen: `libgnss-codes` `8f7c3278`, `libgnss-coding` `ee9010ba`, `libgnss-ephemeris` `ab311054`, `libgnss-util` `cbb70c3f`, `pffft` `fbe9c2b9`; `libgnss-channels` frozen at `35dda006`; sibling `libgnss-gen-e1b` untouched at `81a457db`.
  - `source/e1b_pvt_fallback.c`, `source/e1b_pvt_fallback.h`: shared degraded-PDOP RAIM full-set fallback without a second Hatch pass.
  - `source/e1b_live_engine.c`: solver-global save/restore on every exit/failure, exact Annex-F NeQuick-G corrections applied consistently to code and carrier on the Stage-2 copy with solver fallback, unconditional vacuum Stage-1 pre-solve, restored effective flags per epoch, and live discontinuity resets.
  - `source/e1b_statemachine.c`: shared RAIM fallback use and lossless realtime file replay pacing (wait for ring space instead of evicting unread blocks).
  - `tests/unit/test_pvt_solver.c`, `tests/unit/test_receiver.c`, `tests/validation/validate_e1b_gen_to_recv_e2e.py`: RAIM fallback/no-second-Hatch regressions, solver flag and live Hatch/rate-gate tests, `--mode post-proc|realtime`, and explicit S3 provenance assertions.
  - `.gitignore`, `.github/workflows/ci.yml`: ignore generated build/test directories and unset ephemeris submodule URL override in CI.
  - `README.md`: full qualification evidence section.
- **Who:** Shu Wang
- **What:** Local Phase 0-4 qualification passed; evidence tables are recorded in [README.md](README.md#2026-12-17-phase-0-4-e1b-live-engine-and-qualification-parity-qualifydeps-e1b-integration).
- **Results:** Receiver Release `27/27` (`293.48 s`), receiver sanitizer `27/27` (`908.31 s`), pinned generator Release `21/21` (`338.53 s`), pinned generator sanitizer `21/21` (`890.73 s`); 40 s E2E matrix `4/4` (BOC(1,1) and CBOC(6,1,1/11), post-proc and realtime) with 1.3163–1.9589 m mean 3D error, 6/6 ephemerides, 104 CRC-valid words, 25 fixes, 25/0 zero-flag S3 provenance records/failures, and 8.8866–10.082 m no-atmos distinct solutions.
- **Boundary:** No remote push, PR merge, or promotion to `main` was performed; promotion awaits explicit review/authorization.

## 2026-12-16 — Bitbucket Pipelines CI

- **When:** 2026-12-16
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`
  - `bitbucket-pipelines.yml`
  - `CHANGELOG.md`
- **Who:** Shu Wang
- **What:** Added Bitbucket Pipelines for pull requests and `main`: an Ubuntu
  24.04 build with `ENABLE_COVERAGE=ON`, the same CTest registration/floor/label
  checks as `.github/workflows/ci.yml` (`MIN_TESTS=23` on a standalone checkout),
  and Cobertura XML artifact generation. Private GitLab submodules authenticate
  via the repository Bitbucket Pipelines SSH key or secured
  `gitlab_submodule_{codes,coding,ephemeris,util}_key` variables.
- **Verification:** YAML parses cleanly, every script block passes `bash -n`,
  and the submodule credential setup was exercised in an isolated `HOME` with a
  generated key.

## 2026-12-16 — Qualification remediation: CI floor, solver flags, NeQuick-G parity, E2E harness

- **When:** 2026-12-16
- **Where:** `libgnss-recv-e1b` branch `qualify/deps-e1b-integration`
  - Dependency gitlinks left unchanged and qualified:
    - `lib/libgnss-codes` `8f7c32782be8eeef4c4de7682466818a047fffcf`
    - `lib/libgnss-coding` `ee9010ba4ee65cd3601f38b1b311952618d50895`
    - `lib/libgnss-ephemeris` `ab3110547d25f8d99e3d9b72854eebaf34ad83af`
    - `lib/libgnss-util` `cbb70c3f6548cbb093f5a05a360eeb41765a3448`
    - `lib/pffft` `fbe9c2b96530ce274f12e008336a8202e15b859b`
  - Sibling `libgnss-channels@35dda0066ae97b534178f32c4fa0d16c551abdf8`
    kept frozen; no upstream pin churn.
  - `.github/workflows/ci.yml`
  - `CMakeLists.txt`
  - `examples/main-cli.c`
  - `include/e1b_live_engine.h`
  - `include/receiver.h`
  - `source/e1b_live_engine.c`
  - `source/e1b_statemachine.c`
  - `tests/unit/test_receiver.c`
  - `tests/validation/validate_e1b_gen_to_recv_e2e.py`
  - `README.md`
  - `CHANGELOG.md`
- **Who:** Shu Wang
- **What:** Closed the qualification audit gaps across CI, solver controls,
  atmospheric parity, and end-to-end validation:
  - **CI floor:** corrected the standalone CTest floor to `23` (four
    generator-dependent tests register only when `../libgnss-gen-e1b` is
    present, giving `27` with the sibling), and asserted that the
    `ctest -L e1b` count equals the registered count so labels cannot drift.
  - **Solver flags and lifecycle:** added explicit `tropo`/`iono`/`raim`/`hatch`
    `_set`/`_enabled` fields to `e1b_receiver_config_t`, wired CLI
    `--no-tropo`/`--no-iono`/`--no-raim`/`--no-hatch` propagation for file
    replay, added `enable_hatch` to `e1b_live_opts_t` and gated live Hatch
    preparation/pass-through on it, and saved/restored process-global solver
    controls on init failure and receiver free. `e1b_receiver_init()` now
    null-guards its arguments and routes every failure through the same
    restore path.
  - **Annex-F NeQuick-G parity:** compiled the vendored
    `libgnss-ephemeris` NeQuick-G model/tables into the receiver core and
    replaced the approximate file-replay iono path with exact per-satellite
    `calc_galileo_nequick_delay()` corrections over an autonomous vacuum
    Stage-1 pre-solve/warm-seeded Stage-2 WLS, applying the delay consistently
    to code and carrier and falling back to the solver iono path if exact
    evaluation is unavailable. Restored effective solver flags after each
    epoch.
  - **E2E harness tightening:** the generator-to-receiver CLI harness now
    defaults the truth gate to `15 m` for full-duration runs (`45 m` shorter),
    automatically runs a zero-flag SigMF discovery pass and asserts truth keys
    stay absent (SH-INT-01), adds `--cboc` with `--force-cboc` at `8.192 MS/s`,
    honors `GEN_CLI`/`RECV_CLI` and the CMake `GEN_CLI_BIN` cache override, and
    asserts the `--no-tropo --no-iono` pass is materially distinct.
  - **CI test timeout:** the `Run Unit Tests` step now clears the runner's
    injected `bash -e` so a failing `ctest` is captured and printed instead of
    aborting the step before its output; `ENABLE_COVERAGE` compiles at `-O2`
    with a `900 s` false-lock timeout so instrumented acquisition tests stay
    within the gate; `test_acq_false_lock` builds each deterministic noise
    stream once instead of regenerating it for every PRN.
  - **Unit and docs:** added regressions for explicit solver flags, init/free
    and failed-init global restoration, live Hatch default, and the `8.192
    MS/s` rate classification/warning; cleaned the rate-warning text and README
    test-count/truth-isolation descriptions.
- **Verification:**
  - Standalone Release (no sibling generator): `23/23` CTest, registered and
    `e1b`-labeled counts both `23`.
  - Sibling Release: `27/27` CTest, registered and `e1b`-labeled counts both
    `27`.
  - Sanitizer (ASan + LSan + UBSan + float-cast-overflow): `26/27` passed in
    the parallel suite; `test_acq_false_lock` hit its `600 s` CTest timeout
    under concurrent validation load and passed when rerun in isolation with
    the same sanitizer options in `283 s` (`0/36` noise-only admissions), so
    all `27/27` tests are sanitizer-clean.
  - 40 s BOC(1,1) `4.092 MS/s` CLI validation: explicit truth `12.4448 m`,
    gate PASS, `25` fixes, `6/6` tracked/valid ephemerides, `104` CRC-valid
    words; zero-flag pass `25` fixes, `6/6`, `104` words with truth keys
    absent; `--no-tropo --no-iono` pass `184.2601 m` (`144.213 m` mean shift,
    PASS distinct check).
  - 40 s CBOC(6,1,1/11) `8.192 MS/s` CLI validation (`--cboc --force-cboc`):
    explicit truth `1.9589 m`, gate PASS, `25` fixes, `6/6`, `104` words;
    zero-flag `25` fixes, `6/6`, `104` words with truth keys absent;
    `--no-tropo --no-iono` pass `108.3253 m` (`108.623 m` mean shift).
  - `--no-raim --no-hatch` CLI smoke: `25` fixes, `6/6`, gate PASS at
    `1000 m` limit with `4.1652 m` 3D error.
  - **Coverage report parsing:** with `-O2` instrumentation gcov can emit a
    suspicious hit count at a loop line (GCC bug 68080), so the gcovr
    invocation now passes `suspicious_hits.warn` in addition to
    `negative_hits.warn`; the report still generates instead of failing the
    build.
  - CI timeout fix verified on Release (`27/27` CTest), coverage Release
    (`-O2`: `22/22` remaining CTest tests plus `test_acq_false_lock` PASS in
    `214.6 s`), and sanitizer (`test_acq_false_lock` PASS in `315.2 s` wall,
    `252.8 s` user).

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
