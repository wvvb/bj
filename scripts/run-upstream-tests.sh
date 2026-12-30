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

