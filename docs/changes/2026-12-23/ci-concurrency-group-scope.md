# CI and Documentation shared one concurrency group

Changed 2026-12-23. Same defect recorded in
`libgnss-gen-b1c/docs/changes/2026-12-23/job-scoped-ci-credentials.md` ("Follow-up: the shared
concurrency group…"); this file only covers the group, not the credential recipe, which in this
repository is still the shared `~/.ssh/config` + `git config --global` form.

## What was wrong

`ci.yml` and `docs.yml` both declared

```yaml
concurrency:
  group: ci-${{ github.repository }}
  cancel-in-progress: false
```

so a push, a `workflow_dispatch` and the sibling workflow all competed for the same queue.
`cancel-in-progress: false` protects a run that has already *started*; a run still in the queue is
cancelled when a newer run enters the group. `libgnss-gen-e1b` and `libgnss-gen-l1` lost their first
dispatched Documentation runs that way on 2026-12-23 - both reported `cancelled` with **zero jobs**,
so no step of either ever executed.

## Fix

Both workflows now scope the group per workflow and per ref:

```yaml
  group: ci-${{ github.workflow }}-${{ github.ref }}
```

`${{ github.workflow }}` (the `name:` key: `CI` / `Documentation`) separates the two pipelines and
`${{ github.ref }}` keeps a branch's own runs ordered behind each other. Nothing about workspace
access changes: one self-hosted runner instance executes a single job at a time, so CI and
Documentation were never able to touch the same checkout concurrently - the group was only ever what
made a queued run disposable.

`libgnss-recv-g1` and `libgnss-recv-e1c` already split the group by a `ci-` / `docs-` prefix, and
`libgnss-recv-l1ca` uses `ci-${{ github.ref }}` with `cancel-in-progress: true` in `ci.yml` and no
group at all in `docs.yml`, so neither needed a change.
