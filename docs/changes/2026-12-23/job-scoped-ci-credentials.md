# Job-scoped submodule credentials for the receiver workflows

Changed 2026-12-23. Ports the design recorded in
`libgnss-gen-b1c/docs/changes/2026-12-23/job-scoped-ci-credentials.md` into this repository's `ci.yml`
and `docs.yml`. The concurrency-group fix in `ci-concurrency-group-scope.md` is separate and was not the
cause of what is described here.

## What was wrong

Both workflows authenticated their submodule fetches through two files that every job on this machine
shares:

- `git config --global url.<fake-host>.insteadOf <real-url>`, unwound by `--unset-all` in a cleanup step.
  The unset keys are identical literal strings across the sibling repositories
  (`url."git@gitlab-submodule-coding:cloud-gnss/github-submodules/libgnss-coding.git".insteadOf`), so one
  job's cleanup strips the rewrite out from under another job's fetch that is still in flight, and the
  account-wide `url."git@gitlab.com:".insteadOf "https://gitlab.com/"` is stripped too.
- `>> ~/.ssh/config` plus the unanchored
  `sed -i '/# BEGIN GITLAB SUBMODULES/,/# END GITLAB SUBMODULES/d' ~/.ssh/config`, which being read-copy +
  atomic rename discards a concurrent job's append. `rm -f ~/.ssh/gitlab_submodule_*_key` deletes files a
  sibling job's `IdentityFile` still points at.

Runs `51512926256` (CI #115) and `51512931022` (Documentation #107) both died at `Update Submodules` on
2026-12-23 04:54:0xZ with `remote: ERROR: The project you were looking for could not be found or you
don't have permission to view it` for `libgnss-{coding,util,ephemeris}` — even though the routing step in
this repository does configure those three (`ci.yml` routed `channels`, `coding`, `codes`, `util`,
`ephemeris`). That is the cross-job signature, not a missing secret.

## Almanac

This repository has no `lib/libgnss-almanac` submodule — `.gitmodules` pins `lib/pffft`,
`libgnss-{coding,codes,ephemeris,util}`, and nothing under `source/` or `CMakeLists.txt` references the
almanac group — so there is no almanac route to add here. The almanac gap was a `libgnss-gen-b1i` /
`libgnss-gen-g1` problem and is fixed there.

What this repository does pin that the others do not is `lib/pffft` at
`git@github.com:marton78/pffft.git`, and the old recipe routed it with a **global** rewrite that its
cleanup step then removed for everybody. It is now a job-scoped rewrite to HTTPS, so the fetch needs no
SSH identity at all; `known_hosts` gains a `github.com` entry alongside `gitlab.com`.

## Fix

`tools/ci/git_alias.sh` (copied from `libgnss-gen-b1c`) publishes each rewrite as
`GIT_CONFIG_KEY_n` / `GIT_CONFIG_VALUE_n` / `GIT_CONFIG_COUNT` records on `$GITHUB_ENV` — git 2.31+ reads
those as an extra, highest-precedence config source for this job only. The ssh defaults stanza, the
per-submodule `Host` stanzas, `known_hosts` and the key files move under
`$RUNNER_TEMP/gnss-ci-creds/` (dir 0700, files 0600), reached with
`GIT_SSH_COMMAND="ssh -F $CI_HOME/ssh_config"`, hosts named `gitlab-submodule-<repo>-<name>`.
`ci_alias_init` reads the inherited `GIT_CONFIG_COUNT` so the routing step continues the first step's
numbering instead of erasing it. The cleanup step deletes only its own directory.

## Verification (offline, before dispatch)

- `yaml.safe_load` of both files, `bash -n` on every run body, step counts unchanged (20 / 17+1).
- No leftover shared writes in run bodies.
- Harness with `RUNNER_TEMP` in a scratch dir publishes `GIT_CONFIG_COUNT=15` — 3 from the
  `Force Git…` step (gitlab, pffft, GNSS-matlab) and 12 continued from it by the routing step.
- With those records exported and `ssh` replaced by a logger:
  `git@gitlab.com:cloud-gnss/github-submodules/libgnss-code.git` invokes
  `git@gitlab-submodule-libgnss-recv-e1b-codes`, and `git ls-remote git@github.com:marton78/pffft.git`
  resolves over HTTPS and returned refs — the SSH-pinned URL no longer needs a GitHub key.
  `~/.gitconfig` and `~/.ssh/config` were untouched by the harness.

~~A re-dispatch of CI and Documentation on `qualify/deps-e1b-integration` is still needed for a live
result.~~ Dispatched 2026-12-24: `Documentation #111` is green, and `CI #120` got all credential steps
green but died in the end-to-end leg for a reason this port introduced — the credential cleanup step is
ordered before the one step that still reads the file it deletes. See
`../2026-12-24/ci-credential-cleanup-ordering.md`.
