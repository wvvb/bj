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

OUT=target/libbj
mkdir -p "$OUT" include

case "$(uname -s)" in
    Darwin) LIB="$OUT/libbj.dylib" ;;
    Linux) LIB="$OUT/libbj.so" ;;
    *)
        echo "build-libbj: unsupported operating system: $(uname -s)" >&2
        exit 1
        ;;
esac

echo "[libbj] building $LIB"
blood build bj --release --emit cdylib \
    --emit-header "$OUT/libbj.generated.h" -o "$LIB"

echo "[libbj] building $OUT/libbj.a"
blood build bj --release --emit staticlib -o "$OUT/libbj.a"

raw="$OUT/libbj.generated.h"
norm="$OUT/libbj.header.tmp"
sed -e 's/bj_libbj_bj_eval_options/bj_eval_options/g' \
    -e 's/bj_libbj_bj_eval_info/bj_eval_info/g' \
    "$raw" > "$norm"

if grep -q 'bj_libbj_' "$norm"; then
    echo "build-libbj: unexpected namespace-prefixed type name in generated header:" >&2
    grep -n 'bj_libbj_' "$norm" >&2
    rm -f "$norm"
    exit 1
fi
if ! grep -q 'typedef struct bj_eval_options' "$norm" ||
   ! grep -q 'typedef struct bj_eval_info' "$norm"; then
    echo "build-libbj: generated header is missing the expected struct typedefs" >&2
    rm -f "$norm"
    exit 1
fi

