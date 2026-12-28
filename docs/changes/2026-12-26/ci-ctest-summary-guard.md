# A green suite can read as `unparsable count`: the ctest summary clause is not portable

Changed 2026-12-26. Two workflow fixes — `575dca1` (`.github/workflows/ci.yml`, summary clause) and
`daa5500` (`ci.yml` + `docs.yml`, concurrency group scope, §below) — plus one change record and, after
PR #6 merged a nav that enumerates every page, its own nav entry. No source, test or submodule change.

## The bug

`Run Unit Tests` parses the suite verdict out of ctest's own summary line:

```sh
summary=$(printf '%s\n' "$out" | grep -E '[0-9]+% tests? passed' | tail -1)
ran=$(printf '%s' "$summary" | sed -n 's/^.*out of \([0-9][0-9]*\).*$/\1/p')
failed=$(printf '%s' "$summary" | sed -n 's/^.*\([0-9][0-9]*\) tests\? failed.*$/\1/p')
```

The `failed` sed is anchored on the `, N tests failed` clause. That clause is **not emitted by every
ctest build**, and where it is missing `$failed` is the empty string, so the fail-closed loop right below
it — which is correct to reject a non-numeric rather than read it as zero — reddens a step with nothing to
fail:

```
::error::unparsable count (ran=216 failed= registered=216) in: 100% tests passed out of 216
```

This was observed, not reasoned out. `libgnss-recv-l1ca` **CI #439** (`52044464222`, `d3c2e45`) printed
`100% tests passed out of 216` after 22.39 s of green tests and exited 1 on the line above; `46938c2`
there made CI #440 green. `libgnss-gen-b1c` already carries the guard in
`tools/ci/ctest_gate.sh:46-53`. This repository parses the summary inline, so the port is inline.

## What this repository's runner prints today

**CI #121** (`51632793369`, 2026-12-24, self-hosted) prints the clause:

```
100% tests passed, 0 tests failed out of 28
```

so the pre-fix code parses correctly here and the port is **latent-bug insurance**, not a repair. Unlike
`libgnss-recv-b1i` and `libgnss-gen-b1i`, this workflow has no hosted escape hatch — `runs-on` is plain
`self-hosted` with no `workflow_dispatch` runner input — so the only route to the live failure is a runner
image or ctest upgrade that drops the clause. That is a weak argument for touching a workflow file, and
the reason it is worth doing anyway is that the failure is *silent about its own cause*: it reports an
unparsable count, not a test failure, on a suite that passed.

## The guard

Inserted immediately after the `failed=` line (site at `ci.yml:249`, guard at `:257`):

```sh
if printf '%s\n' "$summary" | grep -Eq '^100% tests? passed out of [0-9]+$'; then
  failed=0
fi
```

Exact match, not `failed=${failed:-0}`: a permissive default would swallow any future rewording of the
summary, including one that reports failures. An unrecognised phrasing still reaches the numeric loop and
still fails closed.

The step's other two probes are unaffected, and were checked rather than assumed:
`registered` (`ctest -N`) and `labeled` (`ctest -N -L e1b`) both read `Total Tests:` from `-N` output, not
the summary line, so the `labeled != registered` guard — the one that catches a test losing its `e1b`
label — behaves identically before and after.

## Verification

The step's `run:` block was extracted from the YAML and executed against a stubbed `ctest`, pre-fix and
post-fix, over five summary lines (`registered` = 216):

| summary | expected | pre-fix | post-fix |
| --- | --- | --- | --- |
| `100% tests passed out of 216` | pass | **exit 1** | exit 0 |
| `100% tests passed, 0 tests failed out of 216` | pass | exit 0 | exit 0 |
| `98% tests passed, 3 tests failed out of 216` | fail | exit 1 | exit 1 |
| `50% tests passed out of 216` | fail | exit 1 | exit 1 |
| `100% tests passed out of 200` (≠ registered) | fail | exit 1 | exit 1 |

The file re-parses with PyYAML; the diff is pure insertion (+10 lines, 0 deletions).

## Not this bug: CI #123 is an OOM at the same step

The tip of `fix/ci-cleanup-order-20261224` (`05f0e08`) is red and it is tempting to file it here. It is a
different class:

**CI #123** (`51995794547`) failed at step 17 `Run Unit Tests`, with step 21 `Cleanup Submodule
Credentials` cancelled. Its logs are expired (`gh run view --log` returns 0 bytes) so this comes from the
job annotations, which read:

```
failure: Process completed with exit code 137.
failure: The operation was canceled.
```

137 is `SIGKILL`. There is no `::error::unparsable count`, no `::error::ctest failed`, and no
`::error::N of M tests failed` annotation — the step's own guards never fired, because the step was killed
rather than deciding. The same commit passed CI #122, and #123 ran in a window where several sibling
repositories' CI and Documentation jobs shared this one machine. So: runner-level kill of the ctest
process, plausibly memory pressure, **not** a test failure and not the summary clause.

Consequence worth stating: the parsing fix does not address #123, and a green #124 is not evidence that
the OOM is gone. If the kill recurs it needs the runner's memory profile, not `ci.yml`.

## Live result — CI #124

**CI #124** (`52047989726`, `575dca1`) came back **success**, all 25 steps, 03:02:40Z → 03:40:38Z. Step 18
`Run Unit Tests` reported through the fixed gate:

```
100% tests passed, 0 tests failed out of 28
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
```

`labeled == registered` still holds at 28, and the end-to-end leg ran and passed, so the exit-137 kill of
#123 did not recur. Read this as **no regression**, nothing more: a green suite exercises the clause path
that already worked before the fix, so it cannot demonstrate the new branch. The three repos whose gates
were drilled against a stubbed ctest (above) are where the clause-less behaviour was actually exercised.

## The shared concurrency group here is a real defect — and it corrected a claim in this record

An earlier draft of this section asserted that because the group is `cancel-in-progress: false`, pushing
this record merely queues another run. **That is wrong**, and the timestamps prove it.

`cancel-in-progress: false` protects *in-progress* runs. Pending runs in the same group are still cancelled
when a newer run arrives. And until `daa5500` CI and Documentation shared one group — `ci.yml:11` and
`docs.yml:11` both declared `group: ci-${{ github.repository }}` as of `575dca1` and `7291210` — so the two
workflows queue against each other instead of running independently:

| run | created | updated | result |
| --- | --- | --- | --- |
| CI #124 (`575dca1`) | 03:02:40 | 03:40:38 | success |
| Documentation #113 (`575dca1`) | 03:02:40 | **03:30:48** | **cancelled** after 28 min queued |
| CI #126 (this record) | 03:30:47 | 04:41:04 | **success** — survived the `daa5500` push, see below |
| Documentation #114 (this record) | 03:30:47 | **03:30:48** | **cancelled, zero jobs created** |

Both pushes produced a CI run and a Documentation run in the same group, and in both cases the Documentation
run lost: #113 sat pending until the next push removed it, #114 died one second after creation with no job
at all. That zero-jobs-immediately shape is the fingerprint of a group cancellation, not of a mkdocs build
error — which is the distinction worth remembering, since a cancelled `Documentation` run on this repository
tells you nothing about the docs it was supposed to build. It also meant that, until `#115`, the only recent
green Documentation runs here — `#111` and `#112` — were both `workflow_dispatch`: a dispatched run arrives
with the group free.

The fix is to scope the group per workflow and ref — `ci-${{ github.workflow }}-${{ github.ref }}` — which
is exactly what `libgnss-gen-b1i` and `libgnss-gen-g1` recorded on 2026-12-23 under
`docs/changes/2026-12-23/ci-concurrency-group-scope.md`.

## That group fix is now on `main` too, as a second commit

`libgnss-recv-e1b` already had that change: commit `26eaaf1` (2026-12-23) on `fix/ci-cleanup-order-20261224`,
carrying the same record path as the siblings. It was pushed to that branch but never merged, so `main` —
the branch that the `push:` trigger actually runs — kept the shared group, and every push to `main` since
continued to cancel its own Documentation run. Hence two commits rather than one: `575dca1` is the summary
clause, `daa5500` cherry-picks `26eaaf1` onto `main` unchanged (both workflow blocks plus its record), kept
separate because it is a different defect and the branch commit's message and provenance are worth preserving
verbatim.

Verified mechanically rather than by eye: both files re-parse with PyYAML and report
`{'group': 'ci-${{ github.workflow }}-${{ github.ref }}', 'cancel-in-progress': False}`, the diff against
`7291210` is +54/−2 over three files, and the clause guard inserted by `575dca1` survives the shift — it
moves from `ci.yml:257` to `:263` because the concurrency comment adds six lines above it, which is the
second reason to cite commits instead of line numbers in this repository.

One consequence is worth separating from the cancellation claim above, and it did not go the way "a push
cancels what is queued" suggests. Whether this push displaced the queued CI #126 turned on group **identity**
rather than mechanism: #126 was queued under `ci-${{ github.repository }}` by `7291210`, whose workflow file
still had the old string, while runs of `daa5500` compute `ci-CI-refs/heads/main` and
`ci-Documentation-refs/heads/main`. Different ids, so the push did not touch #126 — it ran and passed. That
generalises usefully: rewriting a group string does not disturb runs already queued under the old id, so
landing this class of fix can *rescue* a queued run instead of destroying it.

## Live results — CI #126, CI #127 and Documentation #115

All three came back green, and the way they interleave is the actual evidence.

| run | sha | window | result |
| --- | --- | --- | --- |
| CI #126 (`52050945746`) | `7291210` | queued 03:30:47, ran 04:12:24 → 04:41:04 (28m39s) | success, 25/25 steps |
| #115 build-and-deploy | `e20e8bf` | 04:41:11 → 04:41:51 | success, 22/22 steps |
| CI #127 (`52054627529`) | `e20e8bf` | 04:42:57 → 05:11:32 (28m35s) | success, 25/25 steps |
| #115 deploy-pages | `e20e8bf` | 05:11:35 → 05:11:45 | success |

CI #126 — the record commit, which does **not** contain `daa5500` — and CI #127 — the same tree plus both
workflow fixes — printed the same two gate lines:

```
100% tests passed, 0 tests failed out of 28
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
```

and the same end-to-end verdict: `truth_3d_error_m: 0.5874, truth_gate_pass: True`, matching the 0.587 m that
`#121` recorded. Three runs on three different trees, identical number to four significant figures, so neither
`575dca1` nor `daa5500` altered a test outcome or a generated sample. Neither log emits `##[error]` at all —
the string `::error::unparsable count` does appear twice in each, but only as the echoed body of the gate step,
which is worth knowing before grepping for it. `The following tests did not run:` is absent and the only
`skipped` lines are CMake's `Check for working C compiler - skipped`, so 28 is 28 executed, not 28 registered
with silent skips. Both CIs remain no-regression evidence only — a green suite exercises the clause path, not
the new branch, which the stubbed drills in §Verification cover.

**The fix is demonstrated by coexistence, not by verdicts.** `#115` was created in the same second as `#127`
(04:07:01 / 04:07:02) and neither was cancelled, whereas `#114` — created in the same second as `#126` under
the shared group — died one second later with zero jobs. Afterwards the three runs simply queued behind each
other on the one runner: the docs build took it first at 04:41:11 for 47 s, CI #127 ran 04:42:57 → 05:11:32,
and #115's `deploy-pages` job — which cannot precede its own artifact upload — ran in the next ten seconds.
Nothing ever executed concurrently, which is precisely what `26eaaf1`'s message claimed: the group was only
ever what made a queued run disposable, and serialisation came from the single runner instance.

Two log-reading notes, since both look worse than they are. `error_count: 10` in the `Deploy to GitHub Pages`
group is an **input** to `actions/deploy-pages@v4` (its error threshold), not ten errors. And
`Error stopping the SSH agent, proceeding anyway` in `Post Setup SSH for GitLab` is a benign teardown warning
that this repository's docs workflow has printed for a while.

## Scope

The two workflow commits touch workflow metadata only: summary parsing in `575dca1`, the concurrency group id
in `daa5500`. Every build and test command is unchanged by them.

## `main` moved mid-work, and it changed two claims in this record

While these runs were in flight **PR #6 merged `fix/ci-cleanup-order-20261224` into `main`** (`e0fe744`,
04:11:46Z) — the same branch `26eaaf1` came from, which also carried the job-scoped credential port, the
credential-cleanup reorder, `skip deploy-pages on non-main branches` and a `libgnss-util` pin bump. So the
statement above that the cleanup ordering is untouched means *untouched by these two commits*; it changed on
`main` an hour later by way of that merge. The merge kept both fixes cleanly, and it moved the clause guard a
third time: `ci.yml:257` as inserted by `575dca1`, `:263` after the concurrency comment in `daa5500`, `:302`
on the merged tip. Three line numbers for one three-line guard is the argument for citing commits.

That merge also invalidated this paragraph's first version twice. It originally said there was "no nav update
to make here" because `mkdocs.yml` had no `changes/` entry — which mistook absence of an entry for absence of
a requirement, since the `#115` build was already listing this record as an orphan page (quoted exactly, and
with its real log level, under CI #128 below). Then `03e3767` landed from
PR #6 and *did* enumerate every `changes/` page under a `Change Log:` tree, grouping by date exactly as
`libgnss-gen-g1` does. So this repository is in the `libgnss-recv-b1i` / `libgnss-gen-b1i` / `libgnss-gen-g1`
class after all — a new record needs a nav entry — and this commit adds one for itself:

```yaml
    - 2026-12-26:
      - ctest summary clause guard: changes/2026-12-26/ci-ctest-summary-guard.md
```

Checked rather than assumed: all 16 tracked pages under `docs/` resolve against the parsed `nav` after that
entry, so nothing else is orphaned. The cherry-picked `2026-12-23/ci-concurrency-group-scope.md` was already
listed, by `03e3767` rather than by me.

## Live results — CI #128 and Documentation #116, the first pair run from merged `main`

Both were created at 04:11:48Z by the `e0fe744` merge itself — the first CI/Documentation pair where `main`
carries all three fixes (summary clause, scoped group, job-scoped credentials), so these are the runs that
validate the merged tree rather than a branch of it.

| run | sha | window | result |
| --- | --- | --- | --- |
| CI #128 (`52055118366`) | `e0fe744` | queued 04:11:48, ran 05:12:54 → 05:42:42 (29m48s) | success, 25/25 steps |
| Documentation #116 (`52055118384`) | `e0fe744` | queued 04:11:48, ran 05:43:49 → 05:44:37 (48s) | success, 22/22 steps |

CI #128 printed the same two gate lines as #126 and #127, and the same verdict:

```
100% tests passed, 0 tests failed out of 28
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
truth_3d_error_m: 0.5874, truth_gate_pass: True
```

Fourth run, same four significant figures. The `##[error]` count is 0; the single `unparsable count` hit is
again the echoed `echo "::error::…"` line from the step body. One number in that step invites misreading: the
same log prints `truth_3d_error_m: 11.5664` under *no-atmos tracked* — that is the informational
atmosphere-off comparison block, not the gate, and the enforced gate is the 0.5874 m against the 1.0 m bar.

The credential ordering is now confirmed at runtime rather than only by reading `ci.yml`: the step list puts
`Cleanup Submodule Credentials` at **21**, immediately after `Run E1-B Generator to Receiver E2E Harness` at
**20**, with only the action post-hooks (`Post Setup SSH for GitLab` 23, `Post Checkout…` 24) behind it. That
is the property whose absence cost CI #120 exit 128.

Documentation #116 is the run that closes the nav question raised above, and it shows the gap is logged rather
than inferred. `e0fe744` carries this record but not its nav entry, so `Build MkDocs Site` printed:

```
INFO -  The following pages exist in the docs directory, but are not included in the "nav" configuration:
  - changes/2026-12-26/ci-ctest-summary-guard.md
```

Two corrections to the earlier draft of this record follow from that. The message is an **INFO**, not a
WARNING, and it quotes `the "nav" configuration` with the word inside double quotes — grepping for
`not included in the nav` finds nothing, which is how a real orphan page survives a green run. The only
`WARNING` line in #116 is `To disable this warning, set NO_MKDOCS_2_WARNING=1.` from the mkdocs-2 notice. So an
orphaned record cannot redden CI here; it has to be read out of the build log. The entry added in this commit
removes that line, and the site deployed at `https://shuwang1.github.io/libgnss-recv-e1b/`
(`Reported success!`) as before.

As with #127/#115, the demonstration is coexistence: #128 and #116 entered the same second under `e0fe744`,
where the old shared group would have cancelled #116 at creation the way it cancelled #114. Afterwards both
queued behind each other on the single runner, exactly as the group design predicts.

## Live results — CI #129 and Documentation #118, the pair that tests the nav entry

This record's own push produced the third coexistence pair since the group was scoped, and the first tree
where `main` carries the nav entry as well as the fixes: CI #129 (`52064794955`) and Documentation #118 (`52064797715`), created two
seconds apart (05:47:41 / 05:47:43) from `965aa00`.

| run | window | result |
| --- | --- | --- |
| CI #129 | ran 05:47:44 → 06:16:48 (29m04s) | success, 25/25 steps, 0 `##[error]` |
| Documentation #118 | queued 29m, built 06:16:50 → 06:17:44, deployed → 06:17:59 | success, 22/22 and 3/3 steps, 0 `##[error]` |

The order is the reverse of the #128/#116 pair, where the docs build took the runner first: CI #129 started
three seconds after creation and #118 waited for it. Nothing in the group privileges one workflow — which
of the two runs first is whichever reaches the single idle runner, and the other simply queues.

CI #129 is the fifth run through this gate and prints the pair unchanged — `100% tests passed, 0 tests failed
out of 28` then `OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)` — with the same
`truth_3d_error_m: 0.5874, truth_gate_pass: True` as #126, #127 and #128, and the same step order: `Cleanup
Submodule Credentials` at 21 directly behind the E2E leg at 20. It remains no-regression evidence only, since
the intervening commits touch a change record and `mkdocs.yml` and no code, workflow command or fixture.

The value here is the A/B on the orphan notice: #116 and #118 are the same runner, the same workflow and the
same mkdocs version, and this commit's record text plus its two-line `nav:` entry is the whole delta. #116
printed:

```
INFO -  The following pages exist in the docs directory, but are not included in the "nav" configuration:
  - changes/2026-12-26/ci-ctest-summary-guard.md
```

#118 prints no such line at all while still building the page
(`./changes/2026-12-26/ci-ctest-summary-guard/index.html`, `Documentation built in 0.58 seconds`). Compared rather
than eyeballed: the two logs carry six distinct `INFO` shapes in #116 and five in #118, and `diff` reports the
orphan listing as the *only* difference — the record text this commit also adds raises no new link warning.
The single `WARNING`, `To disable this warning, set NO_MKDOCS_2_WARNING=1.`, is present in both. That turns
the sentence above — *the entry added in this commit removes that line* — from an expectation into a
measurement. The 0.63 s → 0.58 s build time is not a signal.

## Scope, restated after the fourth pair

Three post-fix pairs — #127/#115, #128/#116 and #129/#118 — were created within two seconds of each other and
none was cancelled; the pre-fix control in the same list is #126/#114, where #114 died one second after
creation with zero jobs. Across the post-fix runs the ctest gate and the end-to-end verdict are identical on
every tree: 28 of 28 registered, 28 labeled, floor 24, `truth_3d_error_m` 0.587–0.5874. The commits here
changed workflow metadata and docs only.

## A third class at the same step: CI #130 timed out a test while gen-l1 CI #320 shared the machine

`f79989f` produced the fifth pair since the group was scoped — CI #130 (`52071844026`) and Documentation #119
(`52071843902`), both created at 06:56:46Z.

| run | window | result |
| --- | --- | --- |
| CI #130 (`52071844026`) | job picked up 06:58:44; ctest step 06:59:29 → 07:38:51 (39m22s) | **failure at step 17 `Run Unit Tests`**, two `##[error]` lines |
| Documentation #119 (`52071843902`) | `build-and-deploy` 06:56:50 → 06:57:33, `deploy-pages` 07:38:59 → 07:39:10 | success, 22/22 and 3/3 steps, 0 `##[error]` |

`#119` built in 0.45 s with no orphan-page `INFO`, so the nav entry added in `965aa00` holds on this tree too.
Its jobs also bracket CI #130 on the one runner instance: docs built at 06:56:50, before the CI job was picked
up at 06:58:44, and `deploy-pages` ran 8 s after CI #130 released the runner. That is the queueing the scoped
group predicts, not an exception to it.

CI #130's reportable output:

```
24/28 Test #24: test_acq_code_phase_sweep ........***Timeout 900.02 sec
96% tests passed, 1 tests failed out of 28
Total Test time (real) = 2362.57 sec
##[error]ctest failed (exit 8)
##[error]Process completed with exit code 8.
```

The commit touches one markdown file, and the timed-out test is not marginal: 320.24 s in #128, 336.53 s in
#129, against the `TIMEOUT 900` set at `CMakeLists.txt:345` — a 2.7× margin it did not have this time. Every
other long test in the same step inflated too:

| test | #128 | #129 | #130 | #130 ÷ mean(#128,#129) |
| --- | --- | --- | --- | --- |
| 22 `test_tracking_kh_dll` | 7.10 | 7.26 | 6.91 | 0.96 |
| 23 `test_gen_recv` | 19.49 | 19.48 | 18.48 | 0.95 |
| 24 `test_acq_code_phase_sweep` | 320.24 | 336.53 | **Timeout 900.02** | ≥ 2.74 |
| 25 `test_acq_capture_phase_sweep` | 184.89 | 180.72 | 218.96 | 1.20 |
| 26 `test_acq_residual_ghost` | 664.99 | 605.47 | 743.60 | 1.17 |
| 27 `test_half_rate_guard` | 10.78 | 10.51 | 24.48 | 2.30 |
| 28 `test_acq_false_lock` | 213.86 | 218.94 | 404.67 | 1.87 |
| **Total Test time (real)** | 1467.25 | 1424.18 | 2362.57 | 1.63 |

The data-dependent explanation is closed at the source: `tests/validation/test_acq_code_phase_sweep.c:190`
iterates `for (int shift = 0; shift < code_sp; shift += STEP_SAMPLES)` with `STEP_SAMPLES 250` and
`TEST_DUR_S 0.6`, spawns no threads and has no convergence or wall-clock loop. Fixed work, so the seconds
belong to the machine. And the cheap tests show no inflation whatever — #22 and #23 came back *faster*
(0.96×, 0.95×), and #19 `test_rxcap_e1b` moved 12.48 → 12.61 s. That excludes a uniform host-wide slowdown
and dates the load to partway through the step rather than to its start.

**A retraction first, then the cause.** The draft reading of this failure, before this section existed, was
that no other fleet CI had run in the window — a claim checked against every other repository in the fleet.
It was wrong because the query used the wrong slug: it asked `shuwang1/libgnss-gen-l1`, which does not exist —
this machine's `gen-l1` runner serves **`shuwang1/libgnss-gen-l1-mirror`**.
`gh api` answered 404 and that was read as *no runs* instead of *wrong slug*. Enumerating the runner instances under
`/home/shu/Documents/git-runners/github-shuwang1/` and resolving each through its checkout's own `github`
remote gives the actual window:

| job | window | result |
| --- | --- | --- |
| gen-l1 CI #319 | 06:56:53 → 06:58:41 | failure at step 4 `Force Git to use SSH for GitLab` |
| gen-l1 Documentation #309 | 06:56:53 → 06:57:20 | failure |
| gen-l1 CI #320 | **07:00:06 → 08:07:46** | failure at ctest — `45/64 … l1_test_verifier ***Timeout 120.11 sec`, `95% tests passed, 3 tests failed out of 64`, real 3955.33 s |
| gen-l1 Documentation #310 | 07:00:06 → 07:00:31 | failure |

CI #130's ctest began at 06:59:29. gen-l1 CI #320 reached its own ctest step at 07:01:45 (its last summary line
is 08:07:40, less the 3955.33 s it reports) and ran to 08:07:40, so **37m06s of the two suites overlapped** —
every inflated test in #130 sits inside that window. Before 07:01:45 the machine was quiet: CI #130's
`cmake --build` step took 17 s, the same 17–19 s it took in #128 and #129, because this workflow always reuses
the runner's `build/` tree.

What that establishes, and what it did not. The concurrency is measured, not inferred: #320's slow tests drive
the generator, which is OpenMP-parallel (`src/simulator_control.c:897`,
`#pragma omp parallel if(nactive > 1)`) on an eight-core box, and its own `cmake --build --parallel` compiles
across all eight. The *channel* was unresolved at draft time and this section guessed wrong about it — it argued
that time-slicing would inflate the cheap tests too, that #22 and #23 came back faster, and that a working-set
effect therefore fit better. The re-run below shows that argument was an artifact of one run's ordering, and that
the channel is ordinary CPU saturation after all.

CI #320 is *not* a second measurement of the same effect. gen-l1's preceding red runs (#317, #318) died at
step 9 `Update Submodules` and never reached ctest, so that repository has no recent baseline for
`l1_test_verifier`'s 120 s. #320 appears here as the source of the load, not as evidence that the load
mattered.

Two host-level checks came back empty, and they are worth recording because they bound the class. `journalctl`
for 22:50–00:45 local (06:50–08:45Z) contains **no** OOM, kill, throttle or hardware-error events: this is not
CI #123's class. And a `find /home/shu -newermt` sweep over the same window, excluding the runner trees,
returns **no files** — no local validation, capture or build wrote anything to the workspace while #130 ran.
And the host-side version of that check, which does not depend on resolving repository slugs the way the API
query above did: listing every runner instance's `_diag/Worker_*.log` by mtime for 22:58–00:40 local leaves only
**`libgnss-gen-l1`** and **`libgnss-recv-e1b`** — no third runner executed a job while #130's suite ran.

## CI #123's logs are retrievable, and its OOM is confirmed

The section above asserts that #123's *logs are expired (`gh run view --log` returns 0 bytes)*. That was an
artifact of the retrieval path — the same one that returned 0 bytes for gen-b1c CI #165 and #166 — and the
claim is wrong: `GET /repos/shuwang1/libgnss-recv-e1b/actions/jobs/160764226507/logs` returns **301,162 bytes**
for that run. Reading them settles two things the old section had to infer.

The step body explains the opacity: ctest's output is captured (`out=$(ctest --output-on-failure 2>&1)`) and
printed only afterwards (`printf '%s\n' "$out"`), so a `SIGKILL` partway through the run loses the entire test
log. That is why #123's 301 KB contains zero `Test #` lines and no `ctest failed` annotation: between the step's
`##[endgroup]` at 19:19:32Z and `##[error]Process completed with exit code 137.` at 19:44:26Z it prints nothing at
all — 25 minutes of ctest, no output. The earlier reading stands.

The memory-pressure guess does not need to be a guess any more. The host log puts the kill inside a machine-wide
kernel OOM storm:

```
Dec 26 11:40:48 pavilion systemd[1598]: github-runner-libgnss-recv-e1b.service: The kernel OOM killer killed some processes in this unit.
Dec 26 11:40:49 pavilion kernel: HeapHelper invoked oom-killer: gfp_mask=0x140cca(...), order=0, oom_score_adj=0
Dec 26 11:44:25 pavilion systemd[1598]: github-runner-libgnss-recv-e1b.service: The kernel OOM killer killed some processes in this unit.
Dec 26 11:44:32 pavilion kernel: Out of memory: Killed process 973034 (python3) total-vm:4384764kB, anon-rss:3529952kB … oom_score_adj:0
```

11:40:48 and 11:44:25 local are 19:40:48Z and 19:44:25Z — the second wave is one second before the runner
reported 137. That wave names `github-runner-libgnss-{gen-l1c,recv-l1c,recv-e1c,recv-b1i,recv-g1,recv-b1c,
gen-e1c,gen-b1i,gen-e1b,gen-g1,gen-b1c,gen-l1,recv-e1b}.service`, plus a `tmux-spawn-*.scope`, an
`app-org.chromium.Chromium-*.scope` and two `ChatGPT` processes; the largest single victim was a `python3`
holding 3.5 GB resident. `pavilion` has 15 GB total. So #123 was killed by the kernel, not by ctest, and the
cause was desktop/interactive memory on a 15 GB box rather than anything in `libgnss-recv-e1b`. Note also that
`pavilion` logged OOM activity on both Dec 25 (27 unit-level events) and Dec 26 (20), so this is the machine's
normal state under a desktop session, not a one-off.

Four distinct classes therefore share step 17 `Run Unit Tests`, and they are told apart by the annotation, not
by the step:

| class | run | signature |
| --- | --- | --- |
| unparsable count (the bug this record is about) | recv-l1ca CI #439 | `::error::unparsable count (…)` on a green suite |
| kernel OOM `SIGKILL` | CI #123 | `##[error]Process completed with exit code 137.`, no `Test #` lines at all |
| genuine per-test failure | CI #130 | `***Timeout`, `96% tests passed, 1 tests failed out of 28`, `ctest failed (exit 8)` |
| kernel OOM of a *test child* + `OOMPolicy=stop` | CI #133 | step 17 `cancelled`, 18–21 `skipped`, no `Test #` lines, journal `Failed with result 'oom-kill'.` |

## What CI #130 does not say about the clause guard

The step short-circuits before it parses anything:

```
if [ "$rc" -ne 0 ]; then
  echo "::error::ctest failed (exit $rc)"
  exit "$rc"
fi

summary=$(printf '%s\n' "$out" | grep -E '[0-9]+% tests? passed' | tail -1)
```

so in CI #130 the `100% tests passed out of N` clause branch, the `unparsable count` guard and the
`$failed -ne 0` check never executed — `1 of 28 tests failed` is absent from the log for that reason, and only
the exit-status annotation appears. #130 is therefore evidence about the machine, not about the fix: no branch
introduced in `575dca1` was exercised by a red suite. The corollary is worth keeping — because `rc -ne 0`
pre-empts the parse, the clause-less summary can only ever be *reached* on a suite that exits 0, which is
exactly the green-suite case that broke `recv-l1ca` CI #439 and nothing else.

## Re-run: CI #130 attempt 2 is green, and it settles both the tree and the channel

`gh run rerun 52071844026 --failed` re-ran the same `f79989f`, picked up at 16:40:22Z; job `161223881237`
completed 17:17:39Z — success, 0 failed steps, 0 `##[error]` lines:

```
100% tests passed, 0 tests failed out of 28
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
truth_3d_error_m: 0.5874, truth_gate_pass: True
```

Step order is unchanged — `Run Unit Tests` 17, E2E harness 20, `Cleanup Submodule Credentials` 21 last — and the
end-to-end verdict is `0.5874` m, the fifth consecutive run at that value after #126, #127, #128 and #129. So
nothing in `f79989f` was wrong: the markdown CI #130 tested is the markdown attempt 2 shipped.

The re-run also settles the channel, because the machine happened to be busy for the **other** half of the step.
gen-l1 CI #321 ran 15:48:10 → 16:55:15Z, and listing every runner instance's `_diag/Worker_*.log` by mtime for
08:25–09:30 local leaves only gen-l1's and this one's. Ratios against the mean of the two green baselines:

| test | mean(#128,#129) | attempt 1 ÷ mean | attempt 2 ÷ mean |
| --- | --- | --- | --- |
| 19 `test_rxcap_e1b` | 12.54 | 1.01 | 1.10 |
| 22 `test_tracking_kh_dll` | 7.18 | 0.96 | **2.80** |
| 23 `test_gen_recv` | 19.48 | 0.95 | **2.78** |
| 24 `test_acq_code_phase_sweep` | 328.38 | **2.74+** (Timeout 900.02) | **2.21** (726.91 s) |
| 25 `test_acq_capture_phase_sweep` | 182.81 | 1.20 | 0.99 |
| 26 `test_acq_residual_ghost` | 635.23 | 1.17 | 0.97 |
| 27 `test_half_rate_guard` | 10.64 | 2.30 | 0.99 |
| 28 `test_acq_false_lock` | 216.40 | 1.87 | 0.96 |

Attempt 1 is cheap-then-slow, breaking at 07:00:06Z when gen-l1 CI #320 arrived; attempt 2 is slow-then-cheap,
breaking at 16:55:15Z when gen-l1 CI #321 finished. Two runs, boundaries in opposite places, each boundary at the
neighbour's edge to within one test — and in both runs the neighbour was a `gen-l1` job.

That is why the working-set paragraph above is wrong. A co-resident job does inflate the cheap tests, by 2.8×
(#22 7.18 → 20.09 s, #23 19.48 → 54.20 s); in attempt 1 they merely finished 20–40 s before #320 arrived, which a
single log cannot distinguish from immunity. The channel is CPU saturation: these tests are single-threaded, the
neighbour's are not, so a job arriving or leaving mid-step is a step function on whichever tests are live at the
time. `sar` keeps no `/var/log/sa` history and there is no atop data, so the host's utilisation itself is still
unrecorded — but the step function in two independent runs is a stronger measurement than the missing counter
would have been.

Consequence, deliberately not applied here: the `TIMEOUT 900` at `CMakeLists.txt:345` leaves #24 2.7× of headroom
on a quiet machine, and a contended window costs 2.2–2.8×, which is why the same test on the same commit timed
out (attempt 1, ≥900 s), survived at 726.91 s (attempt 2) and normally takes ~328 s. Raising that limit, or making
the fleet serialise heavy steps on this shared box, are both defensible responses; neither is a documentation
change, so neither belongs in this record's commit.

## The control pair: CI #131 and Documentation #120, with nothing else on the machine

`4d70b46` produced the fifth post-fix pair. Both runs were created in the same second, 17:37:54Z, from that sha:
CI #131 (`52146303405`) and Documentation #120 (`52146303343`).

| run | window | result |
| --- | --- | --- |
| Documentation #120 | built 17:37:56 → 17:38:48, deployed 18:09:13 → 18:09:24 | success, 22/22 and 3/3 steps, 0 `##[error]` |
| CI #131 | queued 2m01s, ran 17:39:55 → 18:09:11 (29m16s) | success, 25/25 steps, 0 `##[error]` |

```
100% tests passed, 0 tests failed out of 28
Total Test time (real) = 1436.38 sec
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
truth_3d_error_m: 0.5874, truth_gate_pass: True
```

The sixth consecutive `0.5874`, the step order unchanged (`Run Unit Tests` 17, E2E leg 20, `Cleanup Submodule
Credentials` 21), and the ctest step's own window — group opens 17:40:46.98, next step 18:04:43.41 — is 23m56s,
which is the reported 1436.38 s to the second.

What makes this pair worth recording is that it is the **control** for the contention claim above: no neighbour job
existed to blame. The check is better than the mtime sweep used for CI #130, because the file name is not arbitrary
— `Worker_<UTC>-utc.log` is the job's start, and the mtime is its last write, so each log is an interval and
overlap, not an endpoint, is the test. Sweeping all 265 `*/_diag/Worker_*.log` under
`/home/shu/Documents/git-runners/` for 17:35 → 18:12Z returns exactly three, all from this repository's own runner
instance: 17:37:57 → 17:38:48, 17:39:55 → 18:09:11, 18:09:14 → 18:09:25. Nothing else on the box ran a job while
CI #131 did.

And every test lands at its uncontended time, against the same mean as the two-sided table above:

| test | mean(#128,#129) | #131 | ÷ mean |
| --- | --- | --- | --- |
| 19 `test_rxcap_e1b` | 12.54 | 12.30 | 0.98 |
| 22 `test_tracking_kh_dll` | 7.18 | 6.59 | 0.92 |
| 23 `test_gen_recv` | 19.48 | 18.04 | 0.93 |
| 24 `test_acq_code_phase_sweep` | 328.38 | 313.86 | 0.96 |
| 25 `test_acq_capture_phase_sweep` | 182.81 | 180.55 | 0.99 |
| 26 `test_acq_residual_ghost` | 635.23 | 656.62 | 1.03 |
| 27 `test_half_rate_guard` | 10.64 | 10.60 | 1.00 |
| 28 `test_acq_false_lock` | 216.40 | 206.57 | 0.95 |
| suite real time | 1445.72 | 1436.38 | 0.99 |

Eight tests, ratios inside 0.92–1.03. Two consequences. #22 and #23, which attempt 2 caught at 2.80 and 2.78,
return to 0.92 and 0.93 — that inflation was a window, not a drift in the tree, which is the negative case the
two-sided step function could not supply on its own. And #24 at 313.86 s restores the `TIMEOUT 900` headroom to
2.87×, so the number the paragraph above calls thin is thin **only** when a co-resident job is live; on a quiet
box this test has never come close to the limit.

The pair also measures what scoping the concurrency group does *not* buy. All three jobs here are `runs-on:
self-hosted` — `build-and-deploy`, CI's `build`, and `deploy-pages` — and each runner instance on this box is
registered to exactly one repository, so bare `self-hosted` still means *this* repository's single instance. The
whole push therefore cost 31m30s of wall time served one job at a time: docs build 17:37:56 → 17:38:48, CI queued
those 67 s — while five sibling instances sat idle, which is the proof that they cannot serve this repo — then held
the box for 29m16s, and deploy-pages picked up **two seconds** after CI released it. Separate groups make the queued
run undeletable; they do not make the pair concurrent. The API cannot show any of this: it reports `runner=pavilion`
for all three jobs, and `pavilion` is the configured agent name that every instance under
`/home/shu/Documents/git-runners/github-shuwang1/` shares, so it identifies nothing. Which instance ran a job is
readable only from the `_diag` directory it wrote, and the repository each instance serves is readable from
`<instance>/.runner` — both host-side, both slug-free.

Neither run moves the guard itself. CI #131's suite is green, so it does not reach the parse short-circuit, and the
self-hosted image still prints the comma form `100% tests passed, 0 tests failed out of 28`, so the clause-less
branch `575dca1` adds remains unexercised by any run in this record — it is only reachable on a GitHub-hosted
runner, which this repository's workflow does not request. Documentation #120 is the third consecutive build with no
orphan-nav `INFO` (after #118 and #119), `Documentation built in 0.68 seconds`, and its remaining shapes are the two
`unrecognized relative link` `INFO`s (`../galileo-sdr-sim`, `../libgnss-gen-e1b`) plus the
`NO_MKDOCS_2_WARNING` line.

One gap this sweep exposed, while looking for neighbours: the box also carries **non-`push`** traffic. Re-running the
overlap test for 03:03 → 03:13Z the next morning finds five runner instances busy — gen-l1, gen-l1c, recv-b1i,
recv-e1c and this repository's own — all five the same `Invoke Jules Agent` workflow, fired by `schedule` on staggered minutes per repository. Each
occupied its instance under ten seconds, so this is a latency neighbour rather than a load neighbour: it can delay a job's pickup, and it would not inflate a test's wall time. It is also a live defect worth
naming, and it is fleet-wide rather than local: this repository's #12 (`52214726193`) fails at `Set up job` with
`Unable to resolve action \`google-labs-code/jules-invoke\`, not found`, and `libgnss-gen-l1c` #13 fails the same
step with `Unable to resolve action. Repository not found: google-labs-code/jules-invoke`. Here the weekly schedule
has twelve runs — the last two `failure`, the ten before `cancelled` — so a workflow committed to
`.github/workflows/jules.yml` has never completed, in this repository or the four siblings checked. Nothing in this
record depends on it; it is simply the first thing the overlap sweep turned up.

## CI #132 and Documentation #121: green on an idle box, and 12% slower than the control pair

`92c7b3f` — the control pair's own commit — produced the sixth post-fix pair, both runs created in the same second,
03:26:10Z: CI #132 (`52216828783`, job `161473280385`) and Documentation #121 (`52216828837`).

| run | window | result |
| --- | --- | --- |
| Documentation #121 | built 03:26:12 → 03:27:20, deployed 04:00:38 → 04:00:51 | success, 22/22 and 3/3 steps, 0 `##[error]` |
| CI #132 | ran 03:27:22 → 04:00:36 (33m14s) | success, 25/25 steps, 0 failed steps, 0 `##[error]` |

```
100% tests passed, 0 tests failed out of 28
Total Test time (real) = 1608.41 sec
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
truth_3d_error_m: 0.5874, truth_gate_pass: True
```

Seventh consecutive `0.5874`, step order unchanged (unit tests 17, E2E leg 20, credential cleanup 21), and
the ctest step window accounted: it opens 03:28:30.53 and the next step begins 03:55:23.91, so 26m53s of
step against 1608.41 s (26m48s) reported by ctest — attributed at the time to the captured output being printed
plus the gate's own parse, an explanation **retracted below**: CI #133 attempt 2 shows that print takes 24 ms, so
the 5 s is elsewhere in the step. And, like every other run in this record, a green suite plus the comma-form
summary means the clause-less branch is still untouched.
Documentation #121 is the fourth consecutive build with no orphan-nav `INFO`, `Documentation built in 0.65
seconds`, same two `unrecognized relative link` lines and the same single `WARNING`. The handoffs are
tighter than the #131 pair's: CI took the instance 2 s after `build-and-deploy` released it and
`deploy-pages` 2 s after CI released it, so this push cost 34m41s of wall time on one instance.

The overlap sweep for 03:20 → 04:05Z returns four intervals. Three are this instance's own jobs; the fourth is
`libgnss-recv-e1c` at 03:58:08 → 04:09:01, which began **2m44s after** the ctest step ended and so touched only the
E2E leg and the coverage upload. By the method this record established, CI #132 is an uncontended run — and it is
12.0% slower than the uncontended control, which corrects a sentence above.

The #131 section states that "every test lands at its uncontended time". That phrase has no referent, because *quiet*
is not a fixed point:

| test | #128 | #129 | #131 | #132 | #132 ÷ mean(#128,#129) |
| --- | --- | --- | --- | --- | --- |
| 24 `test_acq_code_phase_sweep` | 320.24 | 336.53 | 313.86 | 324.93 | 0.99 |
| 25 `test_acq_capture_phase_sweep` | 184.89 | 180.72 | 180.55 | 221.01 | 1.21 |
| 26 `test_acq_residual_ghost` | 664.99 | 605.47 | 656.62 | 722.37 | 1.14 |
| 27 `test_half_rate_guard` | 10.78 | 10.51 | 10.60 | 12.19 | 1.15 |
| 28 `test_acq_false_lock` | 213.86 | 218.94 | 206.57 | 253.93 | 1.17 |
| suite real time | 1467.25 | 1424.18 | 1436.38 | 1608.41 | 1.11 |

Four sweep-quiet runs put the suite total anywhere in 1424.18 → 1608.41 s, a 1.13× band. Four of the five rows above
come in 14–21% over their own two-run mean while #24 comes in 1% under it, so the inflation is not even uniform across
tests within one run.

Consequence: **suite wall time is a weak contention probe at the 1.1× scale**, and the paragraph above must not be read
as exonerating a slow run merely because the sweep finds no overlap. What the CI #130 diagnosis rests on is the
*shape*, not the total — cheap tests inflated together (#22 and #23 at 2.80 and 2.78 in #130 attempt 2's early half),
with the discontinuity landing on a neighbour's arrival or departure minute. A single +12% run with no overlapping
interval and no step function is ordinary spread on a box carrying 17 runner instances plus a desktop session.

Two figures survive it. #24 never exceeded 336.53 s across the four uncontended runs, so the `TIMEOUT 900`
headroom on a quiet machine is 2.67× at worst and 2.77× here — the thin-margin argument above is untouched,
and it still has no defence against a co-resident OpenMP job. And the gate itself has printed those same
four lines for the seventh consecutive run — #127 through #132 on six distinct trees plus the re-run of
`f79989f` — which is the point of the guard rather than its proof: the branch that would have caught an
unparsable summary remains reachable only from a GitHub-hosted runner, which this repository's workflow
never requests.

## CI #133: the same OOM, escalated by `OOMPolicy=stop`, so step 17 reads `cancelled` and cleanup never runs

`7c77380` produced the seventh post-fix pair, both runs created 05:08:39Z: CI #133 (`52229240170`) and
Documentation #122 (`52229240239`). Documentation was its usual green; CI #133 died inside step 17 with **no gate
output at all**, and it is a fourth *shape* at that step rather than a fourth cause.

| run | window | result |
| --- | --- | --- |
| CI #133 | 05:08:42 → 05:24:15 (15m33s) | failure: steps 1–16 `success`, 17 `cancelled`, 18–21 `skipped` |
| Documentation #122 | build 05:24:28 → 05:25:39, deploy 05:25:42 → 05:25:56 | success: `Documentation built in 1.19 seconds`, zero `##[error]`, no mkdocs `WARNING` |

The step's group closes at `05:10:08.636` — the echoed-environment dump of the previous step — and the runner's next
line is 13m48.0s later:

```
2026-12-28T05:23:56.680Z ##[error]The runner has received a shutdown signal. This can happen when the runner service is stopped, or a manually started runner is canceled.
2026-12-28T05:24:10Z ##[error]The operation was canceled.
2026-12-28T05:24:10Z Terminate orphan process: pid (1387117) (bash)
2026-12-28T05:24:10Z Terminate orphan process: pid (1387118) (ctest)
2026-12-28T05:24:10Z Terminate orphan process: pid (1426333) (test_acq_residual_ghost)
```

so the retrieved log contains **zero** `Test #` lines: the only `96%`/`100%` in it are build-progress percentages.
That is capture-then-print biting again — the gate holds ctest's output until the suite exits, so a mid-step kill
loses all of it — and this time 13m48s of suite progress went with it. Nothing in `7c77380` is judged by #133: no
`100% tests passed`, no `OK: 28 of 28 registered tests executed`, no `truth_3d_error_m`, and the clause-less branch
is as untouched as the previous six runs left it.

The host journal says what happened, and one line separates #133 from #123:

```
2026-12-27T21:23:52 systemd[1598]: github-runner-libgnss-recv-e1b.service: The kernel OOM killer killed some processes in this unit.
2026-12-27T21:23:53 kernel: containerd invoked oom-killer: gfp_mask=0x140cca(GFP_HIGHUSER_MOVABLE|__GFP_COMP), order=0, oom_score_adj=-999
2026-12-27T21:23:54 kernel: Out of memory: Killed process 1406634 (test_acq_captur) total-vm:997772kB, anon-rss:992776kB, file-rss:8kB, shmem-rss:0kB, UID:1000 pgtables:2000kB oom_score_adj:500
2026-12-27T21:23:54 runsvc.sh[973254]: Sending SIGKILL to runner listener
2026-12-27T21:24:16 systemd[1598]: github-runner-libgnss-recv-e1b.service: Failed with result 'oom-kill'.
2026-12-27T21:24:21 systemd[1598]: Started github-runner-libgnss-recv-e1b.service
```

Those timestamps are local (UTC−8), so 21:23:54 is 05:23:54Z — two seconds before the runner's shutdown line above.
Both #123 and #133 are the same machine-wide kernel OOM on the 8-core / 15 GiB box; what differs is where the kill
landed. In #123 the *step shell* was the victim, so the runner survived to print `exit code 137`. Here the kernel
took a **test child** — 969 MB resident, the 15-character `comm` matching
`test_acq_capture_phase_sweep` (`CMakeLists.txt:369`, ctest #25) — and the unit is configured `OOMPolicy=stop`,
`Restart=always`, `MemoryMax`/`MemoryHigh=infinity`. I sampled `OOMPolicy=stop` on the `gen-b1c` and `recv-e1c`
units too, so that is the fleet template rather than a local choice: an OOM inside a job stops systemd's runner
process, Actions sees the agent vanish, and the step is reported `cancelled` with every later step `skipped`.
`NRestarts=9` on the unit as of this writing, i.e. this is not the first time the box has done that to this runner.
The allocation that broke the back was not even the runner's: `containerd` (`oom_score_adj=-999`) tripped the
killer and the kernel picked the most killable thing it could reach. At the kill, Node 0 held
`active_anon:9087892kB inactive_anon:5663908kB`, `Node 0 Normal free:74228kB`, and the box has one 512 MB swap file:
at 08:55Z it is 511.9 MB used with 11.1 GB of 15.7 GB resident, so a 969 MB allocation has nowhere to go on this
machine at any time of day, let alone with three CI jobs and a GitLab job co-resident.

The overlap sweep explains part of the pressure and, for the first time in this record, is demonstrably incomplete.
Across 05:08 → 05:24Z it returns seven intervals, three of them foreign: `recv-e1c` 05:08:21 → 05:22:38 and again
05:22:41 → 05:23:58, and `gen-l1` 05:16:02 → 05:27:52 — an OpenMP-heavy neighbour of exactly the CI #130 class,
live for the last 8 minutes of the suite. But the journal for that minute also carries a **GitLab CI job running on
this machine** (`runner_name=libgnss-vita49`,
`job_url=https://gitlab.com/cloud-gnss/libgnss-gen-l1/-/jobs/19349168428`), and GitLab runners write no
`_diag/Worker_*.log`. The sweep cannot see it, so "no other job in the window" from the CI #131 section should be
read as "no other *GitHub Actions* job", and the host-side GitLab checks are two commands:

```
find /home/shu/Documents/gitlab-runners/*/builds -maxdepth 5 -type d \
     -newermt '2026-12-27 21:00' ! -newermt '2026-12-27 22:00'      # local time, not UTC
journalctl --user --since '2026-12-27 21:08' --until '2026-12-27 21:26' \
     | grep -oE 'job_url=https://[^ ]+'                             # bare times mean *today*
```

The first hits job workspace directories whose mtimes track the job (21:23 and 21:27 in this window, on the
`libgnss-vita49` instance); the second names the project and job id directly. Both are shell-only and neither needs
a GitLab token, which is the point — the API route needs credentials the runner workflow does not have.

Two consequences land on the credential design this record is about:

- **A unit-level kill skips the job's own cleanup.** `Cleanup Submodule Credentials` is step 21 and was `skipped`,
  so `if: always()` bought nothing: that guard needs a live agent to evaluate it. The private deploy keys,
  `ssh_config` and `known_hosts` under `$RUNNER_TEMP/gnss-ci-creds/` therefore stayed on disk after #133 died, and
  what removed them was the *next* job on that instance — Documentation #122 — whose first real step begins with
  `rm -rf "${RUNNER_TEMP:?}/gnss-ci-creds"` (`ci.yml:51`, `docs.yml:52`). Job-scoping the path is what makes that
  backstop safe; the ordering invariant protects against a step being declared too early, not against the runner
  process being stopped under it.
- **`ssh-agent` processes leak with the unit.** At restart systemd listed **17** left-over agents in one line each —
  `Found left-over process 1351848 (ssh-agent) in control group while starting unit. Ignoring.` — and at 08:55Z the
  box held **106** `ssh-agent` processes across **13** runner units (19 for this one, then `recv-b1i` 13, `gen-b1i` 10,
  `recv-e1c` 9, `gen-b1c` 9, `recv-l1c` 8, `gen-l1` 8, and six more units below that). They are `webfactory/ssh-agent`
  daemons whose units were stopped or restarted, each still holding an unencrypted key in memory, and nothing reaps
  them. The same OOM that costs a 15-minute job also degrades the box for the next one.

Attempt 2 of #133 was launched at 08:53:18Z on the same `7c77380`, deliberately as a full re-run rather than
`--failed`, so it stays comparable with #131 and #132 end to end.

## Re-run: CI #133 attempt 2 is green, on a box that was idle in both kinds of runner

Attempt 2 (job `161613368181`) ran 08:53:23 → 09:22:30Z (29m7s) on the same `7c77380`, as a full re-run rather than
`--failed` for the reason given above. Steps 1–21 are all `success`, step 21 included, so this job
removed its own credentials: `$RUNNER_TEMP/gnss-ci-creds` under that instance's `_work/_temp/` does not exist now,
whereas after attempt 1 it survived until the next job reached its `rm -rf`. The gate block:

```
100% tests passed, 0 tests failed out of 28
Total Test time (real) = 1420.02 sec
OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)
truth_3d_error_m: 0.5874, truth_gate_pass: True
```

That is the eighth consecutive run printing those four lines, and the eighth consecutive `0.5874`. So attempt 1's
failure carries no code signal at all: the tree that could not finish a suite at 05:23Z finished it 3h30m later on the
same commit. The actionable residue is host-side — 511.9 MB of a 512 MB swap file used, `MemoryMax=infinity` on every
runner unit, 106 stranded `ssh-agent`s — and it did not move during the re-run (`NRestarts` stayed 9 and the agent
count stayed 106, which is the point: a clean job leaks nothing, only a stopped unit does).

Two measurements come out of this run that attempt 1 could not give.

**The buffering, seen from the working side.** The gate's `ctest --output-on-failure` invocation is echoed at
`08:54:21.822`, and then the *entire* suite — 28 `Test #` lines plus `Test project …` and the summary — appears between
`09:18:01.876` and `09:18:01.900`: 24 ms. Nothing streams to the Actions log while ctest runs. That is the mechanism
behind #133's log ending on an `##[endgroup]` with zero `Test #` lines, and it also corrects the #132 section: those
0.03 s bracket the reported `1420.02 s` exactly, so the 5 s by which #132's step window exceeded its reported total
was **not** the captured output being printed.

**An idle-box baseline with no gaps.** The interval sweep over 08:53:23 → 09:22:30Z returns exactly one `Worker_*.log`
on the box — attempt 2's own instance — and the GitLab checks above come back empty for the same window (no `job_url=`
lines between 00:50 and 01:25 local, no `builds/` directory touched). Against the mean of #128, #129, #131 and #132,
the five slow tests land at 1.01 / 0.95 / 0.94 / 0.96 / 0.93 and the suite total at 0.96, in that order for
#24 / #25 / #26 / #27 / #28, with 1420.02 s under the previous minimum of 1424.18 s. Different denominator from the
#132 table, which divided by `mean(#128,#129)`; a truly idle box sits near the bottom of the band, not at its middle.

One workflow-side change would make the next OOM diagnosable instead of merely attributable to the journal: let the
gate stream rather than capture, e.g. `set -o pipefail` with `ctest … 2>&1 | tee "$log"` and parse `$log`. A unit-level
kill would then leave the per-test lines on disk. Not attempted here: the step's `rc` short-circuit and its summary
parse both assume the captured variable, the same shape is inline in five repositories (`recv-l1ca`, `recv-b1i`,
`gen-b1i`, `gen-g1` and this one) plus `gen-b1c`'s `tools/ci/ctest_gate.sh`, and a gate rewrite that changes no test
result still needs its own commit in each of them, with explicit instruction.
