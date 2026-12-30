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

