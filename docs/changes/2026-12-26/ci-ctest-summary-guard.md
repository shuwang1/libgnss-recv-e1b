# A green suite can read as `unparsable count`: the ctest summary clause is not portable

Changed 2026-12-26. One workflow fix (`.github/workflows/ci.yml`, commit `575dca1`, pushed to `main`
as `c2a373b..575dca1`) and one change record. No source, test or submodule change.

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

`575dca1` triggered **CI #124** (`52047989726`), which was **still in progress when this record was
committed**; the concurrency group is `cancel-in-progress: false`, so pushing this docs commit queues
another run rather than cancelling it. Append its outcome here (gate line, step, timings) when it lands
rather than predicting it: a green run exercises the clause path that already worked, so what it proves is
"no regression", and only a run under the load that killed #123 says anything about that.

## Scope

Only summary parsing changed. The credential-cleanup ordering, the end-to-end leg and the `ctest -L e1b`
label scheme this step probes are all untouched. `mkdocs.yml` in this repository lists no `changes/` pages
in its `nav`, so there is no nav entry to add here — unlike `libgnss-recv-b1i`, `libgnss-gen-b1i` and
`libgnss-gen-g1`, which enumerate each record and did need one.
