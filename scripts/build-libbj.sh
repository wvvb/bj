#!/bin/sh
# Builds the libbj shared and static libraries and regenerates include/libbj.h.
#
# Artifacts (under target/libbj/):
#   libbj.dylib (macOS) / libbj.so (Linux) - shared library
#   libbj.a                                - static library
#   libbj.generated.h                      - raw Blood --emit-header output
#   libbj.h                                - copy of include/libbj.h
# and include/libbj.h (committed, deterministic).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"

if ! command -v blood >/dev/null 2>&1; then
    if [ -x "$HOME/.blood/bin/blood" ]; then
        PATH="$HOME/.blood/bin:$PATH"
        export PATH
    else
        echo "build-libbj: blood not found on PATH or in \$HOME/.blood/bin" >&2
        exit 1
    fi
fi
