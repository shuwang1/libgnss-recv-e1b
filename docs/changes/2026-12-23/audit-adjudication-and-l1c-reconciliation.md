# Audit Adjudication, E1-B Changelog Publication & L1-C Main Reconciliation (`2026-12-23`)

- **Date:** `2026-12-23`
- **Code Commit(s):** `6a7f1e9` (E1-B CHANGELOG entry), merge `c09e83e`; `2255067` (docs-workflow CHANGELOG publish), merge `f411fd8`; `c94b592` (this audit-adjudication docs entry), merge `29a50e3`; gen-l1c merges `ae9e99b` + `5161883`; recv-l1c GitLab fast-forward to `315d2c5e`
- **Branches:** `libgnss-recv-e1b qualify/deps-e1b-integration` @ `c94b592` (plus this header update), `main` @ `29a50e3` (plus the follow-on merge of this header update); `libgnss-gen-l1c main` @ `5161883` (GitHub + GitLab + local); `libgnss-recv-l1c main` @ `315d2c5e` (GitHub + GitLab + Bitbucket + local)

## Summary of Changes

This entry records the disposition of the cross-repo "Architectural & Implementation Audit Report" (covering `libgnss-gen-l1c`, `libgnss-recv-l1c`, `libgnss-gen-e1b`, `libgnss-recv-e1b`) and the two remediation items that survived verification.

- **Audit adjudication — report largely stale.** Both P1 blockers failed verification against the current tree: (1) the L1-C ISC finding was already fixed — generator `simulator_control.c:26` and both receiver paths (`main_libgnss_recv_l1c_cli.c:1497`, `l1c_live_stream.c:2125`) apply `isc[0]` (ISCL1CP), with regression coverage in `test_simulator_control.c`; (2) the E1-B live-engine parity finding was wrong — `e1b_live_engine.c` contains exact Annex-F `calc_galileo_nequick_delay()` (:1139), carrier-phase compensation (:1971–1979), the RAIM degraded-geometry fallback (:2003 → `e1b_pvt_fallback.c:24`), solver-global save/restore (:1151–1154/1197–1225), and discontinuity resets (:1491/1507/1537/2153). The remaining findings (CI `insteadOf` leak, `MIN_TESTS` floor, `.gitignore` hygiene, missing RAIM test, README drift, three-way main split) were wrong or superseded. Only two items held: an E1-B CHANGELOG documentation gap and lagging L1-C main refs.
- **E1-B CHANGELOG entry (`6a7f1e9`, merge `c09e83e`):** documented commit `7b146b73` (RAIM FDE degraded-geometry fallback: Min-WSSE exclusion re-solve without exclusions on Hatch-smoothed observations when the excluded subset PDOP exceeds 1.5× the all-in-view solve), its promotion path via `81661b9a`, the multi-remote main reconciliation ending at `4bdcdd4`, and the `MIN_TESTS=24` CI floor. Merged to `main` and pushed to GitHub + GitLab (CI `51256474225`, Documentation `51256474243`, both success).
- **CHANGELOG.md published on the MkDocs site (`2255067`, merge `f411fd8`):** `docs.yml` "Prepare Markdown Files for MkDocs" now copies `CHANGELOG.md` into `docs/`, and `mkdocs.yml` nav gains "Changelog" under Documentation. Validated with a local `mkdocs build` before pushing; CI `51362147677` and Documentation `51362147308` both success.
- **L1-C reconciliation (audit item 2, superseded by fresh fetches):** the audit snapshot had both repos' mains *behind* qualify; current state showed them *ahead or diverged*. Resolution per repo:
  - **libgnss-gen-l1c:** GitHub main `2e4e853a` already carried the qualify-tip content byte-identically (`4a0a389` tree == `e2a9a594` tree, `cf653ec`). GitLab main `c7547c2b` lacked the three qualify commits but carried a newer `libgnss-channels` repin (`35dda006 → 833d0c1`, arm64 TDL guard). Reconciled with two additive merges: `ae9e99b` (qualify `e2a9a594` into gitlab main — clean, channels stays `833d0c1`) and `5161883` (github main `2e4e853a` on top — clean; `35dda006` is an ancestor of `833d0c1`, so the pin resolution is lossless). Each merge passed the Release build + CTest **26/26, 0 failed** (including `test_simulator_control`). `5161883` was pushed to both GitHub main and GitLab main as fast-forwards; local `main` fast-forwarded to match.
  - **libgnss-recv-l1c:** qualify `e06f9906` was already an ancestor of GitHub/Bitbucket main `315d2c5e` (4 newer commits: CI fixes, harness hardening, e2e test additions). GitLab main was fast-forwarded `e06f9906 → 315d2c5e` (SHA already CI-validated: GitHub CI + Documentation both success on `315d2c5`); local `main` fast-forwarded in its worktree. No content was pushed that had not already passed CI.
- **Git rules honored:** fast-forward or additive merges only — no force pushes, no rebases of published branches, no pushes without explicit instruction and the per-handoff security gate (skips recorded at each gate; no findings reported by the reviews that were run earlier in the session).

## Verification

- **E1-B live site (post `f411fd8`):** `https://shuwang1.github.io/libgnss-recv-e1b/CHANGELOG/` → HTTP 200, 43,231 bytes, title "Changelog - Libgnss-recv-e1b"; rendered `h2#2026-12-23-record-raim-fde-fallback-promotion-and-main-reconciliation` with 10 list items, 27 inline code spans, all five When/Where/Who/What/Boundary labels; 3× `7b146b73` references; root-page nav links `CHANGELOG/`; active-page nav marker present. (URL is case-sensitive: mkdocs preserves the filename case.)
- **E1-B CI:** runs `51256474225`/`51256474243` (c09e83e) and `51362147677`/`51362147308` (f411fd8) — all success.
- **gen-l1c merges:** `ae9e99b` and `5161883` each: `cmake -B build -DCMAKE_BUILD_TYPE=Release` OK, `ctest` `100% tests passed, 0 tests failed out of 26`.
- **Post-merge tree spot-checks:** `git ls-tree` on `5161883` shows `lib/libgnss-channels` @ `833d0c152cfa…`, `simulator_control.c` uses `eph->isc[0]`, and GitHub-only work (`simulator_set_noise_seed`, almanac auth CI fix) present.

## Final State Record

| Repo | GitHub main | GitLab main | Bitbucket main | Local main | Contains qualify content |
|---|---|---|---|---|---|
| `libgnss-gen-l1c` | `5161883` | `5161883` | n/a | `5161883` | ✅ (ISCL1CP, docs, `channels@833d0c1`) |
| `libgnss-recv-l1c` | `315d2c5e` | `315d2c5e` | `315d2c5e` | `315d2c5e` | ✅ (ancestor of `315d2c5e`) |
| `libgnss-recv-e1b` | `f411fd8` → `29a50e3` | `f411fd8` → `29a50e3` | `81661b9a` → `edfc096` (ff) | `29a50e3` (worktree) | ✅ (incl. RAIM FDE changelog entry, published on site, this docs entry) |

The previously-noted Bitbucket gap was closed later the same day: `origin/main` (Bitbucket) was fast-forwarded `81661b9a → edfc096` — a pure 28-commit fast-forward, no merge commit, no force — containing only commits already CI-validated on GitHub `main`. All three remotes (`github`, `gitlab`, Bitbucket `origin`) now carry identical `main` tips; this follow-up record was committed on `qualify/deps-e1b-integration` and merged into `main` immediately afterward, with the merge pushed to all three remotes.
