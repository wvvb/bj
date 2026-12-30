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


def run_ref(prog):
    p = subprocess.run(
        [ref, "-n", "-L", "tests/upstream/modules", prog],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=20,
    )
    err = p.stderr.decode("utf-8", "replace")
    lines = err.splitlines()
    if lines and lines[-1].startswith("jq: ") and "compile error" in lines[-1]:
        lines = lines[:-1]
    # Normalize resolved module paths so generated output is deterministic.
    modpath = str(Path("tests/upstream/modules").resolve())
    err = "\n".join(lines).replace(modpath, "tests/modules")
    if p.returncode == 0:
        raise SystemExit(f"expected %%FAIL reference failure for: {prog!r}")
    return err


PARSE_PREFIXES = (
    "jq: error: syntax error, unexpected ",
    "jq: error: Invalid escape at line ",
    "jq: error: Invalid characters in \\uXXXX escape at line ",
    "jq: error: Cannot use ",
    "jq: error: May need parentheses around object key expression at ",
    "jq: error: Module metadata must be constant at ",
    "jq: error: Module metadata must be an object at ",
    "jq: error: Import path must be constant at ",
    "jq: error: Possibly unterminated '",
    "jq: error: break requires a label to break to at ",
    'jq: error: try .["field"] instead of .field for unusually named fields at ',
)

parse_fail = []   # (prog, expected_stderr)
later_fail = []   # (prog, expected_stderr)
for prog, ignore, exp in fails:
    err = run_ref(prog)
    if not err:
        raise SystemExit(f"empty reference stderr for %%FAIL: {prog!r}")
    msgs = []
    cur = []
    for line in err.split("\n"):
        if line.startswith("jq: error: "):
            if cur:
                msgs.append("\n".join(cur))
            cur = [line]
        else:
            cur.append(line)
    if cur:
        msgs.append("\n".join(cur))
    is_top_level = all(" at <top-level>, line " in m for m in msgs)
    all_parse_msgs = all(m.startswith(PARSE_PREFIXES) for m in msgs)
    any_parse_msg = any(m.startswith(PARSE_PREFIXES) for m in msgs)
    if is_top_level and all_parse_msgs:
        parse_fail.append((prog, err))
    elif all_parse_msgs and not is_top_level:
        # Syntax/parse error inside an imported module: module-loading phase.
        later_fail.append((prog, err))
    elif not any_parse_msg:
        # Binding/compile/module-resolution phase (M2b/M2c).
        later_fail.append((prog, err))
    else:
        raise SystemExit(
            f"ambiguous %%FAIL classification for {prog!r}:\n{err}"
        )

