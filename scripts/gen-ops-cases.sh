#!/bin/sh
# Regenerates src/jq/ops_corpus_tests.blood from the reference jq 1.8.2 binary.
# The generated test file is committed; `blood test` never invokes the reference.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
python3 - "$REF" <<'PY'
import json, os, subprocess, sys, tempfile
from pathlib import Path

ref = sys.argv[1]

# Operand values are parsed with jq's JSON parser (`--argjson`) so literals
# keep the same decNumber representation as ConstPool.add_json.
values = [
    "null", "true", "false",
    "0", "1", "2", "3", "-1", "1.5", "0.0", "-0.0", "1e3", "1e-3", "1e20",
    "9007199254740993",
    "\"\"", "\"a\"", "\"ab\"", "\"a,b,\"", "\",\"", "\"é\"",
    "\"a\\nb\"", "\"\\\"quoted\\\"\"", "\"\\\\\"",
    "\"abcdefghijklmnopqrstuvwxyz0123456789\"",
    "\"éééééééééééééééééééé\"",
    "[]", "[1]", "[1,2]", "[1,2,1]", "[[1]]", "[null]",
    "{}", "{\"a\":1}", "{\"b\":2}", "{\"a\":1,\"b\":2}",
    "{\"a\":{\"b\":1}}", "{\"a\":{\"c\":2}}",
    "{\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\":1}",
    "[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20]",
]
idx = {v: i for i, v in enumerate(values)}

ops = ["+", "-", "*", "/", "%", "==", "!=", "<", ">", "<=", ">="]

cases = []
seen = set()

def add(a, b, op):
    key = (idx[a], idx[b], op)
    if key not in seen:
        seen.add(key)
        cases.append(key)

def rep(name):
    return idx[name]

# 1) Full type matrix with representative values for every operator.
reps = [
    "null", "true", "false", "0", "1", "1.5", "\"\"", "\"a\"",
    "[]", "[1]", "{}", "{\"a\":1}",
]
for a in reps:
    for b in reps:
        for op in ops:
            add(a, b, op)

# 2) Numeric edge pairs.
nums = ["0", "1", "-1", "1.5", "0.0", "-0.0", "1e3", "1e-3", "1e20", "9007199254740993"]
for a in nums:
    for b in nums:
        for op in ["+", "-", "*", "/", "%", "==", "<", "<="]:
            add(a, b, op)

# 3) String pairs for concat, repeat, split, equality and ordering.
strs = ["\"\"", "\"a\"", "\"ab\"", "\"a,b,\"", "\",\"", "\"é\"", "\"a\\nb\"",
        "\"\\\"quoted\\\"\"", "\"\\\\\"",
        "\"abcdefghijklmnopqrstuvwxyz0123456789\"", "\"éééééééééééééééééééé\""]
for a in strs:
    for b in strs:
        for op in ["+", "/", "==", "!=", "<", "<="]:
            add(a, b, op)
    for op in ["*", "==", "!="]:
        add(a, "3", op)
        add("3", a, op)
    add(a, "-1", "*")
    add(a, "true", "+")
    add(a, "null", "+")

# 4) Arrays and objects: concat, subtraction, recursive merge, equality/order.
arrs = ["[]", "[1]", "[1,2]", "[1,2,1]", "[[1]]", "[null]",
        "[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20]"]
for a in arrs:
    for b in arrs:
        for op in ["+", "-", "==", "!=", "<", "<="]:
            add(a, b, op)
for a in ["{}", "{\"a\":1}", "{\"b\":2}", "{\"a\":1,\"b\":2}",
          "{\"a\":{\"b\":1}}", "{\"a\":{\"c\":2}}",
          "{\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\":1}"]:
    for b in ["{}", "{\"a\":1}", "{\"b\":2}", "{\"a\":1,\"b\":2}",
              "{\"a\":{\"b\":1}}", "{\"a\":{\"c\":2}}"]:
        for op in ["+", "*", "==", "!=", "<", "<="]:
            add(a, b, op)
    add(a, "true", "+")
    add(a, "null", "*")

# 5) Cross-kind representative ordering/equality and error pairs for every
#    special value against boolean/array/object.
for a in values:
    for b in ["true", "[]", "{}"]:
        add(a, b, "==")
        add(a, b, "+")
        add(a, b, "*")

# Evaluate all cases in one reference jq process using --argjson operands so
# literal numbers keep jq's decNumber representation.
with tempfile.TemporaryDirectory() as td:
    prog = os.path.join(td, "corpus.jq")
    program = r'''
def apply($x; $y; $op):
  if $op == "+" then $x + $y
  elif $op == "-" then $x - $y
  elif $op == "*" then $x * $y
  elif $op == "/" then $x / $y
  elif $op == "%" then $x % $y
  elif $op == "==" then $x == $y
  elif $op == "!=" then $x != $y
  elif $op == "<" then $x < $y
  elif $op == ">" then $x > $y
  elif $op == "<=" then $x <= $y
  else $x >= $y
  end;
$cases[] | . as $c | ($vals[$c[0]]) as $x | ($vals[$c[1]]) as $y |
try ("OK:" + ((apply($x; $y; $c[2])) | tojson)) catch ("ERR:" + .)
'''
    with open(prog, "w", encoding="utf-8") as f:
        f.write(program)
    vals_json = "[" + ",".join(values) + "]"
    cases_json = "[" + ",".join(
        '[%d,%d,%s]' % (ai, bi, json.dumps(op)) for ai, bi, op in cases
    ) + "]"
    p = subprocess.run(
        [ref, "-rn", "--argjson", "vals", vals_json,
         "--argjson", "cases", cases_json, "-f", prog],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    if p.returncode != 0:
        sys.stderr.write(p.stderr.decode("utf-8", "replace"))
        raise SystemExit("reference jq failed")
    out_lines = p.stdout.decode("utf-8").splitlines(keepends=False)
    if len(out_lines) != len(cases):
        raise SystemExit(f"expected {len(cases)} lines, got {len(out_lines)}")

records = []
for (ai, bi, op), line in zip(cases, out_lines):
    if line.startswith("OK:"):
        want_ok = True
        expected = line[3:]
    elif line.startswith("ERR:"):
        want_ok = False
        expected = line[4:]
    else:
        raise SystemExit(f"unexpected reference line: {line!r}")
    if any(ord(c) < 0x20 for c in expected):
        raise SystemExit(f"control char in expected: {expected!r}")
    records.append((ai, bi, op, want_ok, expected))

def hexs(s):
    return s.encode("utf-8").hex()

out = []
out.append("// Generated by scripts/gen-ops-cases.sh from .ref/jq-1.8.2; do not edit by hand.")
out.append("namespace bj.jq.ops")
out.append("")
out.append(f"// {len(values)} JSON operand values and {len(records)} differential operator cases.")
out.append('priv const OC_VALUES: str = """')
for v in values:
    out.append(hexs(v))
out.append('"""')
out.append("")
out.append('priv const OC_CASES: str = """')
for ai, bi, op, want_ok, expected in records:
    kind = "ok" if want_ok else "err"
    out.append(f"{ai} {bi} {op} {kind} {hexs(expected)}")
out.append('"""')
out.append("")
out.append(r'''priv fn oc_hex_digit(c: u8) -> u8 {
    if c >= '0' && c <= '9' {
        c - '0'
    } else if c >= 'a' && c <= 'f' {
        c - 'a' + 10
    } else {
        c - 'A' + 10
    }
}

priv fn oc_unhex(s: str) -> std.bytes.Bytes {
    let out = std.bytes.Bytes.with_capacity(s.len() / 2)
    let i: u64 = 0
    while i + 1 < s.len() {
        let hi = oc_hex_digit(s.byte(i))
        let lo = oc_hex_digit(s.byte(i + 1))
        out.push_byte((hi << 4) | lo)
        i += 2
    }
    out
}

