# Job-scoped git URL rewrites for the GitLab submodules.
#
# Source this from a workflow step and call ci_alias_init / ci_alias / ci_alias_flush.
# They append GIT_CONFIG_KEY_n / GIT_CONFIG_VALUE_n / GIT_CONFIG_COUNT records to
# $GITHUB_ENV, which git 2.31+ reads as an extra, highest-precedence config source for
# every later process of THIS job and which disappears with it.
#
# The alternative - `git config --global url.X.insteadOf Y` - takes ~/.gitconfig.lock. On a
# runner host shared by four concurrent jobs (CI and Documentation, two repositories) that
# write either fails outright - run 51486755678 died at 01:55:38 with "could not lock config
# file /home/shu/.gitconfig: File exists" - or is undone by another job's --unset-all while
# this one is still fetching. There is no shared file here, so there is nothing to race.
#
#   . tools/ci/git_alias.sh
#   ci_alias_init
#   ci_alias '<replacement-url>' '<url-to-rewrite>'
#   ci_alias_flush
ci_alias_init() {
    _ci_alias_ready=1
    _ci_alias_n="${GIT_CONFIG_COUNT:-}"
    case "$_ci_alias_n" in
        ''|*[!0-9]*) _ci_alias_n=0 ;;
    esac
}

# ci_alias <replacement> <original>: git rewrites <original> to <replacement> on fetch.
# The two arguments become raw $GITHUB_ENV lines, so they must be single-line and
# URL-shaped: a CR or LF would inject a record for a different key into the runner
# environment, and anything outside this class is not valid in a git URL anyway.
# Requiring ci_alias_init first keeps a mis-ordered call from clobbering the
# GIT_CONFIG_COUNT that an earlier step of the same job published.
ci_alias() {
    if [ -z "${_ci_alias_ready:-}" ]; then
        echo "ci_alias: ci_alias_init was not called" >&2
        return 1
    fi
    if [ -z "$1" ] || [ -z "$2" ]; then
        echo "ci_alias: refusing empty argument" >&2
        return 1
    fi
    case "$1$2" in
        *[!A-Za-z0-9_.:@/~%+=-]*)
            echo "ci_alias: refusing argument with a non-URL character: '$1' '$2'" >&2
            return 1 ;;
    esac
    printf 'GIT_CONFIG_KEY_%s=url.%s.insteadOf\n' "$_ci_alias_n" "$1" >> "$GITHUB_ENV"
    printf 'GIT_CONFIG_VALUE_%s=%s\n' "$_ci_alias_n" "$2" >> "$GITHUB_ENV"
    _ci_alias_n=$((_ci_alias_n + 1))
}

ci_alias_flush() {
    printf 'GIT_CONFIG_COUNT=%s\n' "$_ci_alias_n" >> "$GITHUB_ENV"
}
