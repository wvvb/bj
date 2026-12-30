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

disasm = []
for prog in disasm_programs:
    s, err = ref_disasm(prog)
    if s is None:
        raise SystemExit(f"could not capture disassembly for {prog!r}: {err!r}")
    disasm.append((prog, s))

# Compile-phase %%FAIL cases from upstream (exclude parse-phase and
# module-loading failures) plus curated binding/compile error probes.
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
    "jq: error: try .[\"field\"] instead of .field for unusually named fields at ",
)

error_programs = []
seen_err = set()


def add_error_prog(prog):
    if prog in seen_err:
        return
    seen_err.add(prog)
    error_programs.append(prog)


for prog, ignore, exp in fails:
    err = ref_compile_error(prog)
    msgs = err.split("\n")
    # module-loading errors mention a resolved module path; defer to M2c
    if "tests/modules" in err or " at <top-level>, line " not in err:
        continue
    first = msgs[0]
    if any(first.startswith(p) for p in PARSE_PREFIXES):
        continue
    add_error_prog(prog)

curated_errors = [
    "$nope",
    "break $x",
    "def f: 1; g",
    "def f(x): x; f",
    "def f($x): $x; f(1;2)",
    "def f($a; $b): $a; f(1)",
    "def f: 1;",
    "def f: g; def g: 1; f",
    "1 as $x | 2 as $y | $x+$y+$z",
    "def f: 1; f; $x",
    "label $x | break $y",
    "def f: 1; def g: h; g",
]
for prog in curated_errors:
    add_error_prog(prog)

compile_errors = []
for prog in error_programs:
    compile_errors.append((prog, ref_compile_error(prog)))

out = []
out.append("// Generated by scripts/gen-compile-cases.sh from .ref/jq-1.8.2; do not edit by hand.")
out.append("namespace bj.jq.compile")
out.append("")
out.append(f"// Module-free upstream normal programs verified for compile success: {len(disasm) - len([p for p in extras if p not in normal]) + len(ok_extra)}")
out.append(f"// Exact disassembly comparisons (module-free upstream + curated extras): {len(disasm)}")
out.append(f"// Compile-success-only extras (`$ENV` disassembly is environment-dependent): {len(ok_extra)}")
out.append(f"// Compile-error cases (upstream compile-phase + curated): {len(compile_errors)}")
out.append("")
out.append('priv const TC_DISASM: str = """')
for prog, s in disasm:
    out.append(hx(prog) + " " + hx(s))
out.append('"""')
out.append('priv const TC_OK_EXTRA: str = """')
for prog in ok_extra:
    out.append(hx(prog))
out.append('"""')
out.append('priv const TC_COMPILE_FAIL: str = """')
for prog, err in compile_errors:
    out.append(hx(prog) + " " + hx(err))
out.append('"""')
out.append("")
out.append(f"priv const TC_DISASM_COUNT: u64 = {len(disasm)}")
out.append(f"priv const TC_OK_EXTRA_COUNT: u64 = {len(ok_extra)}")
out.append(f"priv const TC_COMPILE_FAIL_COUNT: u64 = {len(compile_errors)}")
out.append("")
out.append('''priv fn tc_unhex(s: str) -> std.bytes.Bytes {
    let n = s.len() / 2
    let out = std.bytes.Bytes.with_capacity(n)
    let i: u64 = 0
    while i < n {
        let a = s.byte(i * 2)
        let b = s.byte(i * 2 + 1)
        let hi: u8 = if a >= 'a' { a - 'a' + 10 } else { a - '0' }
        let lo: u8 = if b >= 'a' { b - 'a' + 10 } else { b - '0' }
        out.push_byte((hi << 4) | lo)
        i += 1
    }
    out
}

priv fn tc_result_errors(r: CompileResult) -> str {
    let out = ""
    let i: u64 = 0
    while i < r.errors.count() {
        if i > 0 {
            out.push("\\n")
        }
        out.push(r.errors.message(i) ?? "")
        i += 1
    }
    out
}

test "compile corpus: exact disassembly parity" {
    provide { bj.ffi.decnumber.DecNumber, std.sys.Env.Snapshot } {
        let count: u64 = 0
        for line in TC_DISASM.split("\\n") {
            if line.len() > 0 {
                let parts = line.split(" ")
                let src = tc_unhex(parts[0])
                let expb = tc_unhex(parts[1])
                let expected = std.text.from_utf8_lossy(expb.view_of())
                let r = bj.jq.parse.parse(src.view_of(), "<top-level>")
                let args = CompileArgs.new()
                args.use_process_env(false)
                let cr = jq_compile(move r, args)
                assert cr.is_ok()
                let got = bj.jq.bytecode.dump_disassembly(cr.program, 0)
                assert got == expected
                count += 1
            }
        }
        assert count == TC_DISASM_COUNT
    }
}

test "compile corpus: module-free programs compile" {
    provide { bj.ffi.decnumber.DecNumber, std.sys.Env.Snapshot } {
        let count: u64 = 0
        for line in TC_OK_EXTRA.split("\\n") {
            if line.len() > 0 {
                let src = tc_unhex(line)
                let r = bj.jq.parse.parse(src.view_of(), "<top-level>")
                let args = CompileArgs.new()
                args.use_process_env(false)
                let cr = jq_compile(move r, args)
                assert cr.is_ok()
                count += 1
            }
        }
        assert count == TC_OK_EXTRA_COUNT
    }
}

test "compile corpus: compile-phase error messages match reference" {
    provide { bj.ffi.decnumber.DecNumber, std.sys.Env.Snapshot } {
        let count: u64 = 0
        for line in TC_COMPILE_FAIL.split("\\n") {
            if line.len() > 0 {
                let parts = line.split(" ")
                let src = tc_unhex(parts[0])
                let expb = tc_unhex(parts[1])
                let expected = std.text.from_utf8_lossy(expb.view_of())
                let r = bj.jq.parse.parse(src.view_of(), "<top-level>")
                let args = CompileArgs.new()
                args.use_process_env(false)
                let cr = jq_compile(move r, args)
                assert !cr.is_ok()
                assert tc_result_errors(cr) == expected
                count += 1
            }
        }
        assert count == TC_COMPILE_FAIL_COUNT
    }
}
''')
Path("src/jq/compile_corpus_tests.blood").write_text("\n".join(out))
print(
    f"disasm={len(disasm)} ok_extra={len(ok_extra)} "
    f"compile_fail={len(compile_errors)}"
)
PY
