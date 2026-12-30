#!/usr/bin/env bash
# Differential CLI harness entry point. The runner lives in diff-cli.py so that
# binary captures, timeouts, and bounded diffs are handled without shell quirks.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PYTHON=${PYTHON:-python3}

if ! command -v "$PYTHON" >/dev/null 2>&1; then
    echo "diff-cli: '$PYTHON' is required to run the harness" >&2
    exit 2
fi

exec "$PYTHON" "$SCRIPT_DIR/diff-cli.py" "$@"
