#!/bin/sh
# Regenerates src/jq/compile_corpus_tests.blood from the upstream jq 1.8.2
# test files and the reference binary (--debug-dump-disasm and compile-error
# output). The generated test file is committed; `blood test` never invokes the
# reference binary.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
python3 - "$REF" <<'PY'
import os
import re
import select
import subprocess
import sys
import time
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


def is_module_program(prog):
    return bool(re.search(r"(^|[;\s])(import|include|module)\s", prog))


# Capture disassembly from the reference using a pty (stdout is line-buffered
# so the first blank line marks the end of the disassembly even for programs
# that loop or take long at runtime).
def ref_disasm(prog, timeout=2.0):
    master, slave = pty_open()
    p = subprocess.Popen(
        [ref, "-n", "--debug-dump-disasm", prog],
        stdin=subprocess.DEVNULL, stdout=slave, stderr=subprocess.PIPE,
    )
    os.close(slave)
    data = b""
    end = time.time() + timeout
    try:
        while time.time() < end:
            r, _, _ = select.select([master], [], [], 0.02)
            if r:
                try:
                    chunk = os.read(master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                data += chunk
                if b"\r\n\r\n" in data or b"\n\n" in data:
                    break
            if p.poll() is not None:
                while True:
                    r, _, _ = select.select([master], [], [], 0)
                    if not r:
                        break
                    try:
                        c = os.read(master, 65536)
                    except OSError:
                        break
                    if not c:
                        break
                    data += c
                break
    finally:
        os.close(master)
        try:
            p.terminate()
        except Exception:
            pass
        try:
            _, err = p.communicate(timeout=1)
        except Exception:
            p.kill()
            _, err = p.communicate()
    s = data.decode("utf-8", "replace").replace("\r\n", "\n")
    if "\n\n" in s:
        return s.split("\n\n", 1)[0] + "\n", None
    return None, err.decode("utf-8", "replace")


def pty_open():
    import pty
    return pty.openpty()


def ref_compile_error(prog, timeout=10.0):
    p = subprocess.run(
        [ref, "-n", "--debug-dump-disasm", prog],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout,
    )
    err = p.stderr.decode("utf-8", "replace")
    lines = err.split("\n")
    if lines and lines[-1] == "":
        lines = lines[:-1]
    if lines and lines[-1].startswith("jq: ") and "compile error" in lines[-1]:
        lines = lines[:-1]
    if p.returncode != 3 or not lines:
        raise SystemExit(f"expected compile error for {prog!r}, got rc={p.returncode}, stderr={err!r}")
    return "\n".join(lines)


def hx(s):
    return s.encode("utf-8").hex()


# Module-free upstream normal programs. `$ENV` disassembly embeds the process
# environment so it is checked for compile success only; the remaining
# module-free programs get exact byte-for-byte disassembly comparison.
disasm_programs = []
ok_extra = []
for prog in normal:
    if is_module_program(prog):
        continue
    if "$ENV" in prog:
        ok_extra.append(prog)
        continue
    disasm_programs.append(prog)

# Curated extra disassembly programs covering bytecoded builtins, TCO,
# $__loc__, format strings, nested/local definitions, and path/backtracking.
extras = [
    "builtins",
    "$__loc__",
    "[1,2,3]",
    "{a:1,b:2}",
    "{(\"a\"+\"b\"):1}",
    "empty",
    "not",
    "path(.a)",
    "last(.[])",
    "range(0;3)",
    "[range(0;3)]",
    "@base64 \"x\\(.)\"",
    "\"x\\(1+2)\"",
    "def f: f; f",
    "def f: if . then f else . end; f",
    "def f(x): x; def h: f(.); h",
    "def f: .+1; f",
    "def f($x): $x; f(1)",
    "label $out | 1, break $out",
    "try 1 catch 2",
    ".a // .b",
    ". as $x | $x",
    "reduce .[] as $x (0; .+$x)",
    "foreach .[] as $x (0; .+$x; .)",
    "if . then 1 else 2 end",
]
for prog in extras:
    if prog in disasm_programs or prog in ok_extra:
        continue
    if is_module_program(prog) or "$ENV" in prog:
        continue
    disasm_programs.append(prog)

