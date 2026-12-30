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

# Library modules: every .jq file under tests/upstream/modules except the
# deliberately broken syntaxerror module parses as a library with no errors.
lib_ok = []
lib_err = []
for path in sorted(Path("tests/upstream/modules").rglob("*.jq")):
    if not path.is_file():
        continue
    rel = path.relative_to("tests/upstream").as_posix()  # tests/modules/... -> modules/...
    logical = "tests/" + rel
    if "syntaxerror" in rel:
        lib_err.append((logical, path.read_text(), None))
    else:
        lib_ok.append((logical, path.read_text()))
if len(lib_err) != 1:
    raise SystemExit(f"expected one syntaxerror module, got {len(lib_err)}")
syntax_prog, syntax_src, _ = lib_err[0]
p = subprocess.run(
    [ref, "-n", "-L", "tests/upstream/modules", 'import "syntaxerror" as e; .'],
    stdout=subprocess.PIPE,
    stderr=subprocess.PIPE,
    timeout=20,
)
syntax_err = p.stderr.decode("utf-8", "replace")
slines = syntax_err.splitlines()
if slines and slines[-1].startswith("jq: ") and "compile error" in slines[-1]:
    slines = slines[:-1]
syntax_err = "\n".join(slines).replace(
    str(Path("tests/upstream/modules").resolve()), "tests/modules"
)
if "syntax error, unexpected ';'" not in syntax_err:
    raise SystemExit(f"unexpected syntaxerror module error: {syntax_err!r}")


def hx(s):
    return s.encode("utf-8").hex()


def q(s):
    out = '"'
    for ch in s:
        if ch == "\\":
            out += "\\\\"
        elif ch == '"':
            out += '\\"'
        elif ch == "\n":
            out += "\\n"
        elif ch == "\t":
            out += "\\t"
        elif ch == "\r":
            out += "\\r"
        elif ch == "$":
            out += "$$"
        else:
            out += ch
    return out + '"'


out = []
out.append("// Generated by scripts/gen-parse-cases.sh from .ref/jq-1.8.2; do not edit by hand.")
out.append("namespace bj.jq.parse")
out.append("")
out.append("// Extracted from tests/upstream/{jq,man,onig,manonig,base64,uri,optional}.test")
out.append(f"// Normal programs: {len(normal)}")
out.append(f"// %%FAIL parse-phase (main parser errors matching reference): {len(parse_fail)}")
out.append(f"// %%FAIL later-phase (main parser succeeds; compile/binding/module-load errors): {len(later_fail)}")
for prog, err in later_fail:
    first = err.split("\n")[0]
    out.append(f"//   later: {prog} => {first}")
out.append(f"// Library modules under tests/upstream/modules: {len(lib_ok)} clean, 1 parse error")
out.append("")
out.append('priv const PC_NORMAL: str = """')
for prog in normal:
    out.append(hx(prog))
out.append('"""')
out.append('priv const PC_PARSE_FAIL: str = """')
for prog, err in parse_fail:
    out.append(hx(prog) + " " + hx(err))
out.append('"""')
out.append('priv const PC_LATER_FAIL: str = """')
for prog, err in later_fail:
    out.append(hx(prog) + " " + hx(err))
out.append('"""')
out.append('priv const PC_LIBRARY_OK: str = """')
for logical, src in lib_ok:
    out.append(hx(logical) + " " + hx(src))
out.append('"""')
out.append('priv const PC_LIBRARY_ERR: str = """')
out.append(hx(syntax_prog) + " " + hx(syntax_src) + " " + hx(syntax_err))
out.append('"""')
out.append("")
out.append(f"priv const PC_NORMAL_COUNT: u64 = {len(normal)}")
out.append(f"priv const PC_PARSE_FAIL_COUNT: u64 = {len(parse_fail)}")
out.append(f"priv const PC_LATER_FAIL_COUNT: u64 = {len(later_fail)}")
out.append(f"priv const PC_LIBRARY_OK_COUNT: u64 = {len(lib_ok)}")
out.append("")
out.append(f"/// Hex helpers and tests generated from the upstream jq test corpus.")
out.append(f"priv fn pc_hex_digit(c: u8) -> u8 {{")
out.append(f"    if c >= '0' && c <= '9' {{")
out.append(f"        return c - '0'")
out.append(f"    }}")
out.append(f"    if c >= 'a' && c <= 'f' {{")
out.append(f"        return c - 'a' + 10")
out.append(f"    }}")
out.append(f"    0")
out.append(f"}}")
out.append("")
out.append(f"priv fn pc_unhex(s: str) -> std.bytes.Bytes {{")
out.append(f"    let n = s.len() / 2")
out.append(f"    let out = std.bytes.Bytes.with_capacity(n)")
out.append(f"    let i: u64 = 0")
out.append(f"    while i < n {{")
out.append(f"        let hi = pc_hex_digit(s.byte(i * 2))")
out.append(f"        let lo = pc_hex_digit(s.byte(i * 2 + 1))")
out.append(f"        out.push_byte((hi << 4) | lo)")
out.append(f"        i += 1")
out.append(f"    }}")
out.append(f"    out")
out.append(f"}}")
out.append("")
out.append(f"priv fn pc_err_text(r: ParseResult) -> str needs {{ bj.ffi.decnumber.DecNumber }} {{")
out.append(f"    let out = \"\"")
out.append(f"    let i: u64 = 0")
out.append(f"    while i < r.errors.count() {{")
out.append(f"        if i > 0 {{")
out.append(f"            out.push(\"\\n\")")
out.append(f"        }}")
out.append(f"        let m = match r.errors.message(i) {{")
out.append(f"            .Some(x) => x,")
out.append(f"            .None => \"\",")
out.append(f"        }}")
out.append(f"        out.push(m)")
out.append(f"        i += 1")
out.append(f"    }}")
out.append(f"    out")
out.append(f"}}")
out.append("")
out.append(f"test \"parse corpus: normal programs from upstream suites\" {{")
out.append(f"    provide {{ bj.ffi.decnumber.DecNumber }} {{")
out.append(f"        let count: u64 = 0")
out.append(f"        for line in PC_NORMAL.split(\"\\n\") {{")
out.append(f"            if line.len() > 0 {{")
out.append(f"                let src = pc_unhex(line)")
out.append(f"                let r = parse(src.view_of(), \"<top-level>\")")
out.append(f"                assert r.is_ok()")
out.append(f"                count += 1")
out.append(f"            }}")
out.append(f"        }}")
out.append(f"        assert count == PC_NORMAL_COUNT")
out.append(f"    }}")
out.append(f"}}")
out.append("")
out.append(f"test \"parse corpus: parse-phase %%FAIL messages match reference\" {{")
out.append(f"    provide {{ bj.ffi.decnumber.DecNumber }} {{")
out.append(f"        let count: u64 = 0")
out.append(f"        for line in PC_PARSE_FAIL.split(\"\\n\") {{")
out.append(f"            if line.len() > 0 {{")
out.append(f"                let parts = line.split(\" \")")
out.append(f"                let src = pc_unhex(parts[0])")
out.append(f"                let expb = pc_unhex(parts[1])")
out.append(f"                let expected = std.text.from_utf8_lossy(expb.view_of())")
out.append(f"                let r = parse(src.view_of(), \"<top-level>\")")
out.append(f"                assert pc_err_text(r) == expected")
out.append(f"                assert r.program.first == bj.jq.ir.NONE")
out.append(f"                count += 1")
out.append(f"            }}")
out.append(f"        }}")
out.append(f"        assert count == PC_PARSE_FAIL_COUNT")
out.append(f"    }}")
out.append(f"}}")
out.append("")
out.append(f"test \"parse corpus: compile/binding-phase %%FAIL programs parse cleanly\" {{")
out.append(f"    provide {{ bj.ffi.decnumber.DecNumber }} {{")
out.append(f"        let count: u64 = 0")
out.append(f"        for line in PC_LATER_FAIL.split(\"\\n\") {{")
out.append(f"            if line.len() > 0 {{")
out.append(f"                let parts = line.split(\" \")")
out.append(f"                let src = pc_unhex(parts[0])")
out.append(f"                let expb = pc_unhex(parts[1])")
out.append(f"                let expected = std.text.from_utf8_lossy(expb.view_of())")
out.append(f"                assert expected.len() > 0")
out.append(f"                let r = parse(src.view_of(), \"<top-level>\")")
out.append(f"                assert r.is_ok()")
out.append(f"                count += 1")
out.append(f"            }}")
out.append(f"        }}")
out.append(f"        assert count == PC_LATER_FAIL_COUNT")
out.append(f"    }}")
out.append(f"}}")
out.append("")
out.append(f"test \"parse corpus: upstream library modules\" {{")
out.append(f"    provide {{ bj.ffi.decnumber.DecNumber }} {{")
out.append(f"        let count: u64 = 0")
out.append(f"        for line in PC_LIBRARY_OK.split(\"\\n\") {{")
out.append(f"            if line.len() > 0 {{")
out.append(f"                let parts = line.split(\" \")")
out.append(f"                let pathb = pc_unhex(parts[0])")
out.append(f"                let src = pc_unhex(parts[1])")
out.append(f"                let path = std.text.from_utf8_lossy(pathb.view_of())")
out.append(f"                let r = parse_library(src.view_of(), path)")
out.append(f"                assert r.is_ok()")
out.append(f"                count += 1")
out.append(f"            }}")
out.append(f"        }}")
out.append(f"        assert count == PC_LIBRARY_OK_COUNT")
out.append(f"        for line in PC_LIBRARY_ERR.split(\"\\n\") {{")
out.append(f"            if line.len() > 0 {{")
out.append(f"                let parts = line.split(\" \")")
out.append(f"                let pathb = pc_unhex(parts[0])")
out.append(f"                let src = pc_unhex(parts[1])")
out.append(f"                let expb = pc_unhex(parts[2])")
out.append(f"                let path = std.text.from_utf8_lossy(pathb.view_of())")
out.append(f"                let expected = std.text.from_utf8_lossy(expb.view_of())")
out.append(f"                let r = parse_library(src.view_of(), path)")
out.append(f"                assert pc_err_text(r) == expected")
out.append(f"                assert r.errors.count() == 1")
out.append(f"            }}")
out.append(f"        }}")
out.append(f"    }}")
out.append(f"}}")
out.append("")

Path("src/jq/parse_corpus_tests.blood").write_text("\n".join(out))

print(f"normal={len(normal)} parse_fail={len(parse_fail)} later_fail={len(later_fail)} library_ok={len(lib_ok)}")
for prog, err in later_fail:
    print("later:", prog, "=>", err.split("\n")[0])
PY
