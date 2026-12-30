#!/bin/sh
# Runs the upstream jq-1.8.2 test suites against a bj `jq` binary.
#
# Upstream runners compute JQBASEDIR as the parent of the directory holding
# the runner, and expect:
#   $JQBASEDIR/tests/<runner and test files>
#   $JQBASEDIR/tests/modules
#   $JQBASEDIR/tests/jq-f-test.sh
#   a `jq` executable on PATH (tests/jq-f-test.sh execs `jq` directly)
# The tests tree lives in tests/upstream/ here, so stage a temporary root with
# `tests/` entries symlinked to tests/upstream/* and `jq` symlinked to the
# binary under test, then run each unchanged upstream runner from there.
#
# Usage:
#   scripts/run-upstream-tests.sh [suite ...]     (default: all suites)
#   JQ=/path/to/jq scripts/run-upstream-tests.sh
set -u

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
JQ=${JQ:-"$ROOT/jq"}
case "$JQ" in
    /*) ;;
    *) JQ="$(pwd)/$JQ" ;;
esac

if [ ! -x "$JQ" ]; then
    echo "run-upstream-tests: binary not executable: $JQ" >&2
    exit 2
fi

LOGDIR="$ROOT/target/upstream-logs"
mkdir -p "$LOGDIR"

stage=$(mktemp -d "${TMPDIR:-/tmp}/bj-upstream.XXXXXX") || exit 2
cleanup() { rm -rf "$stage"; }
trap cleanup EXIT HUP INT TERM

mkdir -p "$stage/tests"
ln -s "$JQ" "$stage/jq"
for entry in "$ROOT"/tests/upstream/*; do
    ln -s "$entry" "$stage/tests/$(basename "$entry")"
done

ALL_SUITES="jq:jqtest man:mantest onig:onigtest manonig:manonigtest base64:base64test uri:uritest optional:optionaltest utf8:utf8test shell:shtest"

if [ "$#" -gt 0 ]; then
    wanted=" $* "
else
    wanted=""
fi

passed=0
failed=0
failed_names=""

for spec in $ALL_SUITES; do
    name=${spec%%:*}
    runner=${spec#*:}
    if [ -n "$wanted" ]; then
        case "$wanted" in
            *" $name "*) ;;
            *) continue ;;
        esac
    fi
    log="$LOGDIR/$name.log"
    ( cd "$stage" && JQ="$JQ" "./tests/$runner" ) >"$log" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "PASS $name ($runner)"
        passed=$((passed + 1))
    else
        echo "FAIL $name ($runner) exit=$rc log=$log"
        failed=$((failed + 1))
        failed_names="$failed_names $name"
    fi
done

echo "upstream suites: $passed passed, $failed failed"
if [ "$failed" -ne 0 ]; then
    echo "failed:$failed_names"
    exit 1
fi
exit 0
