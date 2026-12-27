# A green suite can read as `unparsable count`: the ctest summary clause is not portable

Changed 2026-12-26. Two workflow fixes — `575dca1` (`.github/workflows/ci.yml`, summary clause) and
`daa5500` (`ci.yml` + `docs.yml`, concurrency group scope, §below) — plus one change record. No source,
test or submodule change.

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
| CI #126 (this record) | 03:30:47 | pending | waiting behind #125 |
| Documentation #114 (this record) | 03:30:47 | **03:30:48** | **cancelled, zero jobs created** |

Both pushes produced a CI run and a Documentation run in the same group, and in both cases the Documentation
run lost: #113 sat pending until the next push removed it, #114 died one second after creation with no job
at all. That zero-jobs-immediately shape is the fingerprint of a group cancellation, not of a mkdocs build
error — which is the distinction worth remembering, since a cancelled `Documentation` run on this repository
tells you nothing about the docs it was supposed to build. It also explains why the only recent green
Documentation runs here, #111 and #112, are both `workflow_dispatch`: a dispatched run arrives with the
group free.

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

One consequence is worth separating from the cancellation claim above. Whether *this* push displaces the
queued CI #126 is a question about group **identity**, not about the mechanism: #126 was queued under
`ci-${github.repository}` by `7291210`, whose workflow file still had the old string, whereas runs of
`daa5500` compute `ci-CI-refs/heads/main` and `ci-Documentation-refs/heads/main`. Different ids, so the
expectation is that #126 is not cancelled by this push and runs once #125 releases the runner, while the new
Documentation run survives alongside its own CI run instead of being discarded by it. Check the run list
rather than trusting that sentence; whatever happened to #126 belongs appended to §Live result when it lands,
and if it does survive it also means the fix is validated by a Documentation run reaching a green verdict
after a same-branch CI push — the shape #113 and #114 could never reach.

## Scope

Both commits touch workflow metadata only: summary parsing in `575dca1`, the concurrency group id in
`daa5500`. The credential-cleanup ordering, the end-to-end leg and the `ctest -L e1b` label scheme this step
probes are all untouched, as is every build and test command. `mkdocs.yml` in this repository has `nav:` at
line 11 but no `changes/` entry in it, so there is no nav update to make here — unlike `libgnss-recv-b1i`,
`libgnss-gen-b1i` and `libgnss-gen-g1`, which enumerate each record and did need one.
