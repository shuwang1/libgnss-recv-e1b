# E2E Harness in CI + Pages Artifact Deploy & Live-Site Recovery (`2026-12-23`)

- **Date:** `2026-12-23`
- **Code Commit(s):** `d3b10b2` (harness defaults, prior session), `1832ccb` (CI harness step), `284f06e` (Release `build-e2e` receiver), merges `7951d2b` / `cb92a94` / `f72c5b7`, docs deploy patch `99a9ad1`, changelog `cb6a80d` (merge `9369417`)
- **Branches:** `qualify/deps-e1b-integration` @ `99a9ad1`; `main` @ `9369417` (GitHub + GitLab; Bitbucket `origin` untouched)

## Summary of Changes

- **E1-B Generator-to-Receiver E2E Harness as a Permanent CI Step (`ci.yml`, `1832ccb` + `284f06e`):** The CI job now clones/updates the private sibling `libgnss-gen-e1b` at `<workspace>/../libgnss-gen-e1b` using the runner's native SSH credentials (`unset SSH_AUTH_SOCK` drops the action-provided agent, which holds only the receiver's GitLab submodule deploy keys and lacks the `libgnss-vita49` / `libgnss-almanac` keys), builds the generator and a **plain Release** receiver (`build-e2e`), and runs `tests/validation/validate_e1b_gen_to_recv_e2e.py --recv "$PWD/build-e2e/libgnss-recv-e1b-cli"` as the final step. The coverage-instrumented main build is too slow for the harness's 900 s per-pass timeout (observed failure in dispatched run `51096719528`); `284f06e` fixes this with the separate Release build.
- **Harness Scenario Defaults (`validate_e1b_gen_to_recv_e2e.py`, `d3b10b2`, prior session):** Default start time `22:00:05` (a `:00` start defers PRN 30 allocation via the 10800 s ephemeris-age gate, yielding 6-SV/PDOP ~9.4 geometry that misses the 1.0 m BOC(1,1) truth gate) and a timeout floor `max(900, duration*10)`.
- **Docs Workflow Migrated to the Pages Artifact Flow (`docs.yml`, `99a9ad1`):** This repo's GitHub Pages site is `build_type: workflow` — GitHub serves it **only** from `deploy-pages` artifacts. The old `mkdocs gh-deploy --force` push to the `gh-pages` branch could never update the live site. `docs.yml` now runs `mkdocs build`, uploads `site/` with `actions/upload-pages-artifact@v3`, and adds a `deploy-pages` job (`needs: build-and-deploy`, `runs-on: self-hosted`, `environment: github-pages`, `actions/deploy-pages@v4`). Workflow permissions changed from `contents: write` to `contents: read` + `pages: write` + `id-token: write`.
- **Repository Visibility Restored to Public:** The repo had become private, which froze the Pages site at the Sep-27 Jekyll deployment artifact (legacy build API 403, `DELETE /pages` 422, no rebuild on branch pushes). Making it public was a prerequisite for the artifact deploy flow; raw gh-pages content also became unauthenticated-accessible again.

## Live-Site Recovery Timeline (`2026-12-22` → `2026-12-23`)

1. Live URL `https://shuwang1.github.io/libgnss-recv-e1b/` served a stale Jekyll render of README (16,132 bytes, `Last-Modified` Sep-27, deployment `d200b77`) because the `jekyll-gh-pages.yml` workflow had been removed from `main` and December pushes never redeployed.
2. Pages source switched `main@/` → `gh-pages@/` (persisted, but no effect — branch source is inert under `build_type: workflow`).
3. Repo found **private**; all rebuild paths blocked (403/422). Repo made public.
4. `docs.yml` patched to the artifact flow (`99a9ad1` → merge `f72c5b7`, pushed to GitHub + GitLab).
5. CI run `51223625610` (f72c5b7): **success**, harness step `truth_3d_error_m: 0.5874, truth_gate_pass: True`, `PASS: generator -> receiver E1-B CLI validation` — byte-identical to local validation.
6. Documentation run `51223625574`: **success**; live site flipped ~20 s later.
7. Cleanup: empty trigger commit `b329b63` removed from `gh-pages` (`--force-with-lease` back to `d160c12`), Pages source setting cosmetically restored to `main@/` (inert under workflow build type), then the `gh-pages` branch **deleted entirely** (site served from artifacts, branch unreferenced). Commit `d160c12` remains recoverable locally if the branch is ever needed again.

## Verification

- **CI (`51223625610`, f72c5b7):** success — full coverage build, unit tests, coverage report, and E2E harness all green. Harness: tracked PRNs `[2, 3, 7, 13, 25, 26, 30]`, 123 CRC-valid words, 24 fixes, `truth_3d_error_m: 0.5874` (gate 1.0 m), zero-flag S3 provenance 24 records / 0 failures, no-atmos override shift 11.579 m.
- **Documentation (`51223625574`, f72c5b7):** success — Doxygen, MkDocs build, artifact upload, and `deploy-pages` all green.
- **Live site (post-changes):** HTTP 200, 79,700 bytes, 242 MkDocs/Material markers, 17 harness/e2e references (matching the cb92a94 README), title "Libgnss-recv-e1b", `Last-Modified: Wed, 23 Dec 2026 02:52:20 GMT` — unaffected by the gh-pages branch deletion.
- **Prior dispatched branch run (`51102591731`, cb92a94):** success with the same harness results, confirming determinism.

## Final State Record

| Item | State |
|---|---|
| Repo visibility | **public** (GitHub `shuwang1/libgnss-recv-e1b`) |
| `main` | `9369417` — GitHub + GitLab in sync; Bitbucket `origin` untouched |
| CI | `ci.yml` includes the E2E harness step; `MIN_TESTS=24` floor; self-hosted runner `pavilion` |
| Docs deploy | `docs.yml` → `upload-pages-artifact` + `deploy-pages` job (`github-pages` environment) |
| Pages config | `build_type: workflow`, `source: main@/` (inert), `public: true`, HTTPS enforced |
| `gh-pages` branch | **deleted** (deploy artifact is the serving source) |
| Live site | serving current MkDocs docs for cb92a94 content; `https://shuwang1.github.io/libgnss-recv-e1b/` |