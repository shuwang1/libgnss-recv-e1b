# Changelog — libgnss-recv-e1b

## 2026-12-17 — Remove Bitbucket Pipelines from main

- **When:** 2026-12-17
- **Where:** `libgnss-recv-e1b` branch `main`
  - `bitbucket-pipelines.yml` (removed)
  - `CHANGELOG.md`
- **Who:** Shu Wang
- **What:** Removed `bitbucket-pipelines.yml` from `main` so Bitbucket no
  longer runs its own pipeline configuration; CI remains on the self-hosted
  GitHub Actions runner.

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
