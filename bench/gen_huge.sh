#!/bin/sh
# Opt-in wrapper around the Blood-native bench/gen_huge.blood generator.
# Builds/caches a release binary under ignored target/bench/ on demand.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
SRC="$SCRIPT_DIR/gen_huge.blood"
BUILD_DIR="$REPO_ROOT/target/bench/gen_huge_pkg"
BIN="$REPO_ROOT/target/bench/gen_huge"
DATA_DIR="$SCRIPT_DIR/data"

usage() {
    cat <<'EOF'
Usage:
  bench/gen_huge.sh <command> [args]

Commands:
  ndjson <GB> [out] [--force]
      Write the default output bench/data/huge_<GB>gb.ndjson unless `out` is given.
  array <GB> [out] [--force]
      Write the default output bench/data/array_<GB>gb.json unless `out` is given.
  deep <GB> [out] [--depth N] [--force]
      Write the default output bench/data/deep_nested_<GB>gb.json unless `out` is given.
      Default depth is 9000 total container nesting levels (allowed 3..9000).
  all [--force]
      Explicitly generate the default server bundle:
        bench/data/huge_20gb.ndjson        (20 GB)
        bench/data/huge_25gb.ndjson        (25 GB)
        bench/data/deep_nested_25gb.json   (25 GB, depth 9000)

  -h, --help
      Show this help and exit.

<GB> is an exact decimal number of GB (1 GB = 1,000,000,000 bytes). Integers
and fractional values (up to 9 decimal places) are accepted, e.g. 0.0001 for a
100,000-byte smoke file or 20 for 20,000,000,000 bytes.

Options:
  --force    Regenerate even when the output file already exists and is nonempty.
             Without --force, existing nonempty outputs are skipped.
  --depth N  Deep mode only; total container nesting levels (default 9000).

Examples:
  bench/gen_huge.sh ndjson 20
  bench/gen_huge.sh array 5 bench/data/custom_array.json
  bench/gen_huge.sh deep 25 bench/data/custom_deep.json --depth 9000
  bench/gen_huge.sh ndjson 0.0001 /tmp/smoke.ndjson --force
  bench/gen_huge.sh all --force

Each single mode writes to a sibling temporary file and atomically renames it
on success; progress is reported on stderr. Parent directories are created.

WARNING: `all` writes about 70 GB total (20 GB + 25 GB + 25 GB) and needs at
least ~70 GB of free disk space. This generator is opt-in: it never runs
automatically and only generates data when this script is explicitly called
with a mode.
EOF
}

die() {
    echo "gen_huge: $*" >&2
    echo "Try '$0 --help' for usage." >&2
    exit 2
}

valid_gb() {
    gb=$1
    case "$gb" in
        ''|*[!0-9.]*|.*|*.|*.*.*) return 1 ;;
    esac
    case "$gb" in
        *[1-9]*) ;;
        *) return 1 ;;
    esac
    frac=${gb#*.}
    if [ "$frac" != "$gb" ] && [ "${#frac}" -gt 9 ]; then
        return 1
    fi
    whole=${gb%%.*}
    if [ "${#whole}" -gt 4 ] || [ "$whole" -gt 1000 ]; then
        return 1
    fi
    return 0
}

valid_depth() {
    d=$1
    case "$d" in
        ''|*[!0-9]*) return 1 ;;
    esac
    if [ "${#d}" -gt 4 ]; then
        return 1
    fi
    if [ "$d" -lt 3 ] || [ "$d" -gt 9000 ]; then
        return 1
    fi
    return 0
}

ensure_bin() {
    if [ -x "$BIN" ] && [ ! "$SRC" -nt "$BIN" ]; then
        return 0
    fi
    if command -v blood >/dev/null 2>&1; then
        BLOOD=blood
    elif [ -x "$HOME/.blood/bin/blood" ]; then
        BLOOD="$HOME/.blood/bin/blood"
    else
        echo "gen_huge: blood compiler not found in PATH or $HOME/.blood/bin/blood" >&2
        return 1
    fi
    mkdir -p "$BUILD_DIR" "$(dirname -- "$BIN")"
    cp "$SRC" "$BUILD_DIR/gen_huge.blood"
    cat > "$BUILD_DIR/package.blood" <<'PKG'
Package {
    name: "gen_huge"
    version: "0.1.0"
    entry: "gen_huge.main"
}
PKG
    echo "gen_huge: building release generator -> $BIN" >&2
    (CDPATH= cd -- "$BUILD_DIR" && "$BLOOD" build --release -o "$BIN") >&2
    if [ ! -x "$BIN" ]; then
        echo "gen_huge: build finished without an executable at $BIN" >&2
        return 1
    fi
}

file_size() {
    wc -c < "$1" | tr -d ' '
}

run_one() {
    mode=$1
    gb=$2
    out=$3
    depth=$4
    force=$5

    if [ -n "$out" ]; then
        :
    else
        case "$mode" in
            ndjson) out="$DATA_DIR/huge_${gb}gb.ndjson" ;;
            array) out="$DATA_DIR/array_${gb}gb.json" ;;
            deep) out="$DATA_DIR/deep_nested_${gb}gb.json" ;;
            *) die "internal error: unknown mode $mode" ;;
        esac
    fi

    if [ "$force" -eq 0 ] && [ -f "$out" ] && [ -s "$out" ]; then
        size=$(file_size "$out")
        echo "gen_huge: skip $out ($size bytes; exists; use --force to regenerate)" >&2
        return 0
    fi

    mkdir -p "$(dirname -- "$out")"
    ensure_bin
    if [ "$mode" = "deep" ]; then
        if [ -n "$depth" ]; then
            "$BIN" deep --gb "$gb" --output "$out" --depth "$depth"
        else
            "$BIN" deep --gb "$gb" --output "$out" --depth 9000
        fi
    else
        "$BIN" "$mode" --gb "$gb" --output "$out"
    fi
}

if [ $# -lt 1 ]; then
    usage >&2
    exit 2
fi

cmd=$1
case "$cmd" in
    -h|--help)
        usage
        exit 0
        ;;
esac
shift

case "$cmd" in
    ndjson|array)
        gb=""
        out=""
        force=0
        while [ $# -gt 0 ]; do
            case "$1" in
                --force) force=1 ;;
                -h|--help) usage; exit 0 ;;
                --*) die "unknown option for $cmd: $1" ;;
                *)
                    if [ -z "$gb" ]; then
                        gb=$1
                    elif [ -z "$out" ]; then
                        out=$1
                    else
                        die "too many arguments for $cmd"
                    fi
                    ;;
            esac
            shift
        done
        [ -n "$gb" ] || die "missing <GB> argument for $cmd"
        valid_gb "$gb" || die "invalid <GB> value: $gb (use a positive decimal number, e.g. 0.0001 or 20)"
        run_one "$cmd" "$gb" "$out" "" "$force"
        ;;
    deep)
        gb=""
        out=""
        depth=""
        force=0
        while [ $# -gt 0 ]; do
            case "$1" in
                --force) force=1 ;;
                --depth)
                    [ $# -ge 2 ] || die "missing value for --depth"
                    depth=$2
                    shift
                    ;;
                --depth=*)
                    depth=${1#--depth=}
                    ;;
                -h|--help) usage; exit 0 ;;
                --*) die "unknown option for deep: $1" ;;
                *)
                    if [ -z "$gb" ]; then
                        gb=$1
                    elif [ -z "$out" ]; then
                        out=$1
                    else
                        die "too many arguments for deep"
                    fi
                    ;;
            esac
            shift
        done
        [ -n "$gb" ] || die "missing <GB> argument for deep"
        valid_gb "$gb" || die "invalid <GB> value: $gb (use a positive decimal number, e.g. 0.0001 or 25)"
        if [ -z "$depth" ]; then
            depth=9000
        fi
        valid_depth "$depth" || die "invalid --depth value: $depth (allowed 3..9000)"
        run_one deep "$gb" "$out" "$depth" "$force"
        ;;
    all)
        force=0
        while [ $# -gt 0 ]; do
            case "$1" in
                --force) force=1 ;;
                -h|--help) usage; exit 0 ;;
                *) die "unknown argument for all: $1" ;;
            esac
            shift
        done
        echo "gen_huge: 'all' writes up to ~70 GB (20 GB + 25 GB + 25 GB); ensure about 70 GB free disk space" >&2
        run_one ndjson 20 "$DATA_DIR/huge_20gb.ndjson" "" "$force"
        run_one ndjson 25 "$DATA_DIR/huge_25gb.ndjson" "" "$force"
        run_one deep 25 "$DATA_DIR/deep_nested_25gb.json" 9000 "$force"
        ;;
    *)
        die "unknown command: $cmd"
        ;;
esac
