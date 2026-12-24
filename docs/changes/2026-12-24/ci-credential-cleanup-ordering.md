# The credential cleanup step ran before the one step that still needed it

Changed 2026-12-24, `ea45feb` on `qualify/deps-e1b-integration`. Follows
`../2026-12-23/job-scoped-ci-credentials.md`, which moved the submodule credentials under
`$RUNNER_TEMP/gnss-ci-creds/`; that record ends "A re-dispatch of CI and Documentation … is still needed
for a live result", and the Documentation half of it is now green — see *Live result* below. The CI half
found a defect in the port that is about step ordering, not about the race the port fixes.

## What CI #120 showed

Run `51627310063` (`CI #120`, `6fbd18d`, workflow_dispatch, 16:43:13Z → 17:10:52Z) ended **failure** with
every credential step green and the last real step dead:

| steps | outcome |
|---|---|
| 1–11 — clean, checkout, routing, known-hosts, `Update Submodules`, `Verify submodules match their recorded pins`, `Cleanup Submodule Credentials` | success |
| 12–20 — deps, CMake, Build, `Run Unit Tests` (**28 of 28, floor 24**), gcovr, Codecov | success |
| 21 `Run E1-B Generator to Receiver E2E Harness` | **failure, exit 128** |
| 40 Post Set up Python | skipped · 41–43 Post SSH / checkout / complete | success |

The port's own claims held: all five deploy keys resolved (`channels`, `coding`, `codes`, `util`,
`ephemeris` ED25519 fingerprints logged), the private submodules really fetched
(`libgnss-codes@8f7c327`, `libgnss-coding@ee9010b`, `libgnss-ephemeris@483b986`, `libgnss-util@cbb70c3`,
`lib/pffft@fbe9c2b` plus three nested), pins verified with no `+`/`-`, and neither 2026-12-23 failure
signature — `project you were looking for could not be found` or an unresolved `gitlab-submodule-*` host —
appears anywhere in the log.

Step 21's whole output was:

```
Can't open user config file /home/shu/…/libgnss-recv-e1b/_work/_temp/gnss-ci-creds/ssh_confi: No such file or directory
fatal: Could not read from remote repository.
```

## Root cause: the cleanup step is ordered ahead of a consumer

`Cleanup Submodule Credentials` (`if: always()`) was declared tenth, immediately after the pin check, and
its body is `rm -rf "$RUNNER_TEMP/gnss-ci-creds"`. The E2E step is declared last, and since `ff01458` it
re-exports

```sh
export GIT_SSH_COMMAND="ssh -F ${RUNNER_TEMP:?RUNNER_TEMP is unset}/gnss-ci-creds/ssh_config -o StrictHostKeyChecking=accept-new"
```

so by the time it runs, the file `-F` names has been deleted for ten steps, and ssh treats a missing `-F`
file as fatal rather than falling back to defaults. `_work/libgnss-gen-e1b` does not exist on the runner —
the harness sibling lives in the *repository* workspace, one level above the runner `_work` directory — so
the step's first command is the `git clone` and that is where the job dies.

The environment survives; only the file does not. `GIT_CONFIG_KEY_0…14` / `GIT_CONFIG_COUNT=15` and
`GIT_CONFIG_GLOBAL` are `$GITHUB_ENV` records that live for the whole job, so the alias rewrite still
applies at step 21 — which is exactly why `ff01458` was needed in the first place: `libgnss-gen-e1b` pins
the same four GitLab projects, so its recursive `submodule update` gets rewritten to the
`gitlab-submodule-libgnss-recv-e1b-<name>` hosts, and those exist only as `Host` stanzas inside the file
the cleanup step removes.

### The truncated filename is a red herring

`ssh_confi` is not a second bug. The path is **101** characters and OpenSSH formats this message through
`%.100s`, so the final `g` is cut from the *printout* only. Nothing references a file named `ssh_confi`;
counting the characters before writing this up is the whole check.

## History of this step across the port

| run | commit | E2E step | cause |
|---|---|---|---|
| CI #114 | `c2a373b` (pre-port) | success | `GIT_SSH_COMMAND="ssh -o StrictHostKeyChecking=accept-new"` — no `-F`, so it used the runner account's own `~/.ssh/id_*` on both hosts and ignored the job's artifacts entirely |
| CI #118 | `91e0f9b` (port) | failure 128 | still no `-F`; `ssh: Could not resolve hostname gitlab-submodule-libgnss-recv-e1b-channels` — the fake hosts resolve only through the job-private ssh config |
| CI #119 | `fe7d94e` | skipped | unrelated: `Upload results to Codecov` exit 255 and the E2E step is not `if: always()` |
| CI #120 | `6fbd18d` (adds `-F`) | failure 128 | `-F` file deleted ten steps earlier |

`ff01458` therefore fixed #118's signature and exposed the ordering defect behind it. The pre-port recipe
was accidentally immune: it shared `~/.ssh/config` and the runner's own keys, which no in-job cleanup
removed.

## Fix

Move `Cleanup Submodule Credentials` to the end of the step list, keeping `if: always()` — Actions runs
`always()` steps in declared order after the rest are skipped, so a job that fails before the E2E step
still deletes the keys, and a job that gets there keeps the ssh config alive long enough to use it. No
other change: step count stays 20, the body is untouched, and the routing, alias and known-hosts steps are
unmodified.

Verified offline before dispatch: `yaml.safe_load` parses, `bash -n` clean on all 16 run bodies, step count
unchanged at 20, and `Cleanup Submodule Credentials` is the last entry with `Run E1-B Generator to Receiver
E2E Harness` immediately before it.

## Scope — this repository only

recv-e1b is the only ported repository with a consumer after the cleanup. Grepping each repo's `ci.yml` for
`gnss-ci-creds` / `ssh -F` yields only the clean step, the routing step, the known-hosts step and the
cleanup step itself in `libgnss-gen-b1c`, `libgnss-gen-b1i`, `libgnss-gen-g1` and `libgnss-recv-b1i`;
`libgnss-recv-e1b` additionally hits `Run E1-B Generator to Receiver E2E Harness`. Nothing to backport.

## Live result

`Documentation #111` (`6fbd18d`, 16:44:17Z) — **success**: the job-private ssh config, the private-gitconfig
shadow and the repo-prefixed aliases carry a real docs build and deploy on this runner.

`CI #121` (`51632793369`, `ea45feb`, 17:17:22Z → 17:47:35Z, 1813 s) — **success, 21/21 steps green** with
`Cleanup Submodule Credentials` now last, immediately after the E2E leg:

| | result |
|---|---|
| 9 `Update Submodules` / 10 `Verify … recorded pins` | success — same five submodules + `pffft` and three nested, no `+`/`-` |
| 17 `Run Unit Tests` | `OK: 28 of 28 registered tests executed, 28 labeled e1b, 0 failed (floor 24)` |
| 20 `Run E1-B Generator to Receiver E2E Harness` | **success** — `git clone … libgnss-gen-e1b` over the `-F` config (`From github.com:shuwang1/libgnss-gen-e1b`), the generator's own GitLab submodules recursed, `tracked PRNs: [2, 3, 7, 13, 25, 26, 30]`, `CRC-valid words: 123, fixes: 24`, `truth_3d_error_m: 0.5874, truth_gate_pass: True` against the 1.0 m bar, `PASS: generator -> receiver E1-B CLI validation` |
| 21 `Cleanup Submodule Credentials` | success |

The second pass of the harness prints `no-atmos … truth_3d_error_m: 11.5664, mean position shift: 11.579 m`;
that is the atmosphere-off demonstration the script expects, not a gate — only the primary pass and the
zero-flag pass are compared against `max_pos_error`
(`tests/validation/validate_e1b_gen_to_recv_e2e.py:168-169,235-236`).

`ff01458` plus `ea45feb` are therefore what the port needed in this repository: keep `-F` on the re-export,
and keep the file alive until every consumer has run.
