#!/bin/sh
# Regenerates src/jq/parse_corpus_tests.blood from the upstream jq 1.8.2
# test files and the reference binary. The generated test file is committed;
# `blood test` never invokes the reference binary.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
python3 - "$REF" <<'PY'
import subprocess
import sys
from pathlib import Path

ref = sys.argv[1]

ver = subprocess.run([ref, "--version"], stdout=subprocess.PIPE).stdout.decode().strip()
if ver != "jq-1.8.2":
    raise SystemExit(f"reference binary is not jq-1.8.2: {ver!r}")

TEST_FILES = [
    "jq.test", "man.test", "onig.test", "manonig.test",
    "base64.test", "uri.test", "optional.test",
]


def skipline(s):
    p = 0
    while p < len(s) and s[p] in " \t":
        p += 1
    return p >= len(s) or s[p] == "#" or (s[p] == "\r" and p + 1 == len(s))


def extract_tests(text):
    lines = text.split("\n")
    out = []
    i = 0
    while i < len(lines):
        if skipline(lines[i]):
            i += 1
            continue
        if lines[i] in ("%%FAIL", "%%FAIL IGNORE MSG"):
            ignore = lines[i] == "%%FAIL IGNORE MSG"
            i += 1
            if i >= len(lines):
                break
            prog = lines[i]
            i += 1
            expected = []
            while i < len(lines) and not skipline(lines[i]):
                expected.append(lines[i])
                i += 1
            out.append((prog, "fail", ignore, expected))
            continue
        prog = lines[i]
        i += 1
        # Normal test: program, input JSON, expected outputs until blank/comment.
        if i < len(lines):
            i += 1
        while i < len(lines) and not skipline(lines[i]):
            i += 1
        out.append((prog, "normal", False, []))
    return out


normal = []
fails = []
for fn in TEST_FILES:
    for prog, kind, ignore, exp in extract_tests(Path("tests/upstream", fn).read_text()):
        if kind == "normal":
            normal.append(prog)
        else:
            fails.append((prog, ignore, exp))

