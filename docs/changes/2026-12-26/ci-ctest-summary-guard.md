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
