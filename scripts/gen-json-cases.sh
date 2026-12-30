#!/bin/sh
# Regenerates src/json/corpus_tests.blood from the reference jq 1.8.2 binary.
# The generated test file is committed; `blood test` never invokes the reference.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
python3 - "$REF" <<'PY'
import re
import subprocess
import sys
from pathlib import Path

ref = sys.argv[1]

def run_ref(args, inp):
    p = subprocess.run([ref] + args, input=inp,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return p.returncode, p.stdout, p.stderr

ver = subprocess.run([ref, '--version'], stdout=subprocess.PIPE).stdout.decode().strip()
if ver != 'jq-1.8.2':
    raise SystemExit(f"reference binary is not jq-1.8.2: {ver!r}")

# ---------------- valid corpus inputs ----------------
valid = [
    b"", b" \t\r\n", b"   \n  \t\r ",
    b"null", b"true", b"false",
    b"0", b"-0", b"0.0", b"-0.0", b"1", b"-1", b"1.5", b"-1.5",
    b"1e2", b"1E+2", b"1e-2", b"1.2300", b"0.0001", b"1e15", b"1e16",
    b"1e-5", b"9007199254740993", b"13911860366432393",
    b"123456789012345678901234567890",
    b"1.2345678901234567890123456789",
    b"1e999", b"1e-999", b"1E+1000", b"9E999999999", b"1E-999999999",
    b"1e1000000000", b"1e-10000000000",
    b"NaN", b"nan", b"sNaN", b"-sNaN", b"Infinity", b"-Infinity", b"inf",
    b".5", b"1.", b"+1", b"01", b"-01", b"00",
    b"5e-324", b"1.7976931348623157e308",
    b"1\x00x", b"NaN\x00x", b"1\x00 2",
    b'""', b'"hello"', b'"a\\"b\\\\c\\/d"', b'"\\b\\f\\n\\r\\t"',
    b'"\\u0000\\u001f\\u007f"', b'"\\u0080\\u00e9\\u20ac"',
    b'"\\ud83d\\udca9"', b'"\\uDC00"', b'"\\uDC00\\uDC01"',
    b'"a\x80b"', b'"a\xc0\xafb"', b'"\xe2\x82"', b'"\xed\xa0\x80"',
    b'"\xf4\x90\x80\x80"', b'"\xf0\x9f\x92\xa9"', b'"a\x7fb"',
    b'"a\\u0000b"', b'"line\\nbreak"', b'"\xc3\xa9\xe2\x82\xac"',
    b"[]", b"{}", b"[1,2,3]", b'{"a":1,"b":2,"c":3}',
    b'{"a":1,"b":2,"a":3}',
    b'{"b":1,"a":2,"aa":3,"":4,"\xc3\xa9":5,"z":6}',
    b'{"a\x80":1,"b":2}',
    b'[[],{},[1,[2,[3]]],{"x":{"y":[]}}]',
    b'{"":null,"k":"v","n":-0,"a":[true,false]}',
    b'{"\\u00e9":1,"z":2,"a":3}',
    b'{"a":1,"a":2,"b":3,"a":4}',
    b'{"a":[{"b":"\\u0000"},{"a":[]},{}]}',
    b'["\\ud83d\\udca9",1e1000]',
    b"1 2", b"{}{}", b"[] []", b'"a""b"', b"1[2]", b'1"a"',
    b'1 2\n{"a":3}\t[4]',
    b"\xef\xbb\xbf1", b'\xef\xbb\xbf{"a":1} \n 2', b"  \n\t\r 1 \r\n 2 \n ",
    b"[[[[[[[[[[0]]]]]]]]]]",
    b'{"a":{"b":{"c":{"d":{"e":{"f":0}}}}}}',
    b"[" + b",".join(str(i).encode() for i in range(32)) + b"]",
]

# dedupe preserving order
seen = set()
valid_unique = []
for x in valid:
    if x not in seen:
        seen.add(x)
        valid_unique.append(x)
valid = valid_unique

