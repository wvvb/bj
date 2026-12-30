#!/bin/sh
# Regenerates src/value/corpus_tests.blood from the reference jq 1.8.2 binary.
# The generated test file is committed; `blood test` never invokes the reference.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
python3 - "$REF" <<'PY'
import json, math, random, struct, subprocess, sys
from pathlib import Path

ref = sys.argv[1]

def run_ref(args, input_bytes=None):
    p = subprocess.run([ref] + args, input=input_bytes,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if p.returncode != 0:
        raise SystemExit(f"jq reference failed ({args}): {p.stderr.decode('utf-8','replace')}")
    return p.stdout.decode('utf-8')

# ---------------- native f64 formatting corpus ----------------
bits_list = []
def add_bits(x):
    if x not in bits_list:
        bits_list.append(x)

for h in [
    0x0000000000000000, 0x8000000000000000,
    0x3FF0000000000000, 0xBFF0000000000000,
    0x0000000000000001, 0x8000000000000001,
    0x0000000000000002, 0x000FFFFFFFFFFFFF,
    0x0010000000000000, 0x0010000000000001,
    0x7FEFFFFFFFFFFFFF, 0xFFEFFFFFFFFFFFFF,
    0x7FF0000000000000, 0xFFF0000000000000,
    0x7FF8000000000000, 0x7FF0000000000001,
    0xFFF8000000000000,
    0x3FEFFFFFFFFFFFFF, 0x3FF0000000000001,
    0x4340000000000000, 0x433FFFFFFFFFFFFF,
    0x4340000000000001, 0x43E0000000000000,
    0x3FB999999999999A, 0x3FC999999999999A,
    0x3FD3333333333333, 0x3FF199999999999A,
    0x3F1A36E2EB1C432D, 0x3EE4F8B588E368F1,
    0x3F50624DD2F1A9FC, 0x3F1A36E2EB1C432C,
]:
    add_bits(h)

for s in [
    "0.1", "0.2", "0.3", "0.30000000000000004", "1.5", "3.141592653589793",
    "1e15", "1e16", "1.5e16", "1.5e17", "1e-4", "1e-5", "1.5e-7",
    "1.7976931348623157e308", "1.7976931348623155e308",
    "2.2250738585072014e-308", "2.225073858507201e-308",
    "2.2250738585072012e-308", "2.2250738585072013e-308",
    "5e-324", "1e-323", "0.00009999999999999999",
    "9999999999999999", "10000000000000001", "9007199254740992",
    "9007199254740993", "1.0000000000000002", "1.0000000000000004",
    "0.5000000000000001", "12345678901234567890",
    "1.2345678901234567", "4.9406564584124654e-324",
]:
    x = float(s)
    add_bits(struct.unpack(">Q", struct.pack(">d", x))[0])

rng = random.Random(0xB1D0C0DE)
for _ in range(512):
    add_bits(rng.getrandbits(64))
# A few targeted near-tie / exponent-boundary patterns.
for h in [
    0x4340000000000000, 0x4340000000000001, 0x433FFFFFFFFFFFFF,
    0x3FF0000000000001, 0x3FEFFFFFFFFFFFFF,
    0x0010000000000001, 0x000FFFFFFFFFFFFE,
    0x7FEFFFFFFFFFFFFE, 0x7FEFFFFFFFFFFFFD,
]:
    add_bits(h)

def classify(h):
    sign = (h >> 63) & 1
    exp = (h >> 52) & 0x7FF
    frac = h & ((1 << 52) - 1)
    if exp == 0x7FF:
        if frac != 0:
            return "nan"
        return "ninf" if sign else "pinf"
    if exp == 0 and frac == 0:
        return "nzero" if sign else "pzero"
    return "finite"

special_expected = {
    "nan": run_ref(["-cn", "nan + 0"]).strip(),
    "pinf": run_ref(["-cn", "infinite + 0"]).strip(),
    "ninf": run_ref(["-cn", "0 - infinite"]).strip(),
    "nzero": run_ref(["-cn", "(0 - 1) * 0"]).strip(),
    "pzero": run_ref(["-cn", "0"]).strip(),
}

finite_reprs = []
finite_bits = []
for h in bits_list:
    if classify(h) in ("finite", "pzero"):
        x = struct.unpack(">d", struct.pack(">Q", h))[0]
        finite_reprs.append(repr(x))
        finite_bits.append(h)
json_input = ("[" + ",".join(finite_reprs) + "]").encode()
out = run_ref(["-c", "map(. + 0)[]"], json_input)
finite_expected = out.splitlines()
if len(finite_expected) != len(finite_reprs):
    raise SystemExit(f"expected {len(finite_reprs)} native outputs, got {len(finite_expected)}")
expected_by_bits = {}
for h, exp in zip(finite_bits, finite_expected):
    expected_by_bits[h] = exp

f64_records = []
for h in bits_list:
    kind = classify(h)
    if kind in ("finite", "pzero"):
        exp = expected_by_bits[h]
    else:
        exp = special_expected[kind]
    if any(c.isspace() for c in exp) or exp == "":
        raise SystemExit(f"bad expected token for {h:x}: {exp!r}")
    f64_records.append((f"{h:x}", exp))

