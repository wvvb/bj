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

# ---------------- literal parse/format + to-f64 corpus ----------------
literal_tokens = [
    # canonical small/large integers, bounds, leading zeros/+ forms
    "0", "-0", "1", "-1", "9", "10", "100", "1000000000",
    "9999999999999999", "10000000000000000", "99999999999999999",
    "100000000000000000", "9007199254740992", "9007199254740993",
    "13911860366432393", "9223372036854775807", "-9223372036854775808",
    "18446744073709551615", "-18446744073709551615",
    "123456789012345678901234567890", "-123456789012345678901234567890",
    "+1", "0001", "-0001", "00.1", "+0.50", ".5", "1.", "0.",
    # canonical decimals and zero/format boundaries
    "0.0", "-0.0", "0.00", "-0.00", "0.000000", "-0.000000",
    "0.0000000", "-0.0000000", "1.0", "1.00", "1.000", "1.50", "1.500",
    "1.2300", "100.00", "10.00", "100e-2", "1e+0", "0.0001e4",
    "0.1", "0.2", "0.30000000000000004", "1.1",
    "0.000001", "0.0000001", "0.0000012300", "-0.0000012300",
    "12345678901234567.8", "1.2345678901234567", "1.23456789012345678",
    "0.00000000000000000001",
    "1.2345678901234567890123456789", "-0.12345678901234567890123456789",
    "12345678901234567890.12345678901234567890",
    # exponents, decimal64/binary64 boundaries, huge exponents
    "1e0", "1e+0", "1E+0", "1e15", "1e16", "1e-4", "1e-5", "1e-7",
    "1e-19", "1e-20", "5e-21", "1e308", "1e1000", "-1e1000", "1e-1000",
    "1E+1000", "-1E+1000", "9E999999999", "9999999999E999999990",
    "1E-999999999", "0.000000001E-999999990", "1e999999999",
    "1e-999999999", "1e1000000000", "1e-10000000000", "5E500000000",
    "5E-5000000000", "10000E500000000", "10000E-5000000000",
    "0e-1000", "0e+0", "-0e0", "1.0e+2", "12.3400e-02",
    "1.7976931348623157e308", "2.2250738585072014e-308", "5e-324",
    "2.4703282292062327e-324", "2.4703282292062328e-324",
    # specials accepted by decNumberFromString
    "NaN", "-NaN", "sNaN", "-sNaN", "Infinity", "+Infinity", "-Infinity",
    "inf", "-inf", "INF",
    # malformed literals that must stay InvalidNumber
    "NaN1", "NaN10", "NaN100", "NaN0", "1e", "1e+", "1e--2", "0x10",
    "1_0", "1..2", "1.2.3", "--1", "+", "-", ".", "e10",
]
# de-duplicate, preserve order
seen = set()
lit = []
for t in literal_tokens:
    if t not in seen:
        seen.add(t); lit.append(t)
lit_json = json.dumps(lit, separators=(",", ":")).encode()
lit_out = run_ref(["-rn", "--argjson", "xs", lit_json.decode(),
                   '$xs[] | try tonumber catch "INVALID" | tostring'])
lit_expected = lit_out.splitlines()
if len(lit_expected) != len(lit):
    raise SystemExit(f"expected {len(lit)} literal outputs, got {len(lit_expected)}")

f64_lit_out = run_ref(["-rn", "--argjson", "xs", lit_json.decode(),
                       '$xs[] | try (tonumber + 0) catch "SKIP" | tostring'])
f64_lit_expected = f64_lit_out.splitlines()
if len(f64_lit_expected) != len(lit):
    raise SystemExit(f"expected {len(lit)} literal-to-f64 outputs, got {len(f64_lit_expected)}")

def is_neg_zero_literal(tok):
    if not tok.startswith("-"):
        return False
    body = tok[1:]
    low = body.lower()
    if not body or "inf" in low or "nan" in low:
        return False
    mant = body.replace("E", "e").split("e")[0]
    if not mant or any(c not in "0123456789." for c in mant):
        return False
    return any(c == "0" for c in mant) and all(c in "0." for c in mant)

lit_records = []
lit_f64_records = []
for tok, exp, fexp in zip(lit, lit_expected, f64_lit_expected):
    if any(c.isspace() for c in tok) or any(c.isspace() for c in exp):
        raise SystemExit(f"whitespace in record: {tok!r} {exp!r}")
    lit_records.append((tok, exp))
    if exp != "INVALID":
        # jq's `+ 0` turns negative zero into positive zero; the raw native
        # conversion of a negative-zero literal is -0.0 (formats as -0).
        if is_neg_zero_literal(tok):
            fexp = special_expected["nzero"]
        if any(c.isspace() for c in fexp):
            raise SystemExit(f"whitespace in f64 expected: {fexp!r}")
        lit_f64_records.append((tok, fexp))

# ---------------- literal neg/abs differential corpus ----------------
valid_lit = [tok for tok, exp in lit_records if exp != "INVALID"]
valid_lit_json = json.dumps(valid_lit, separators=(",", ":")).encode()
neg_abs_out = run_ref(["-rn", "--argjson", "xs", valid_lit_json.decode(),
                       '$xs[] | (tonumber) | [(-.), length] | map(tostring) | join(" ")'])
neg_abs_expected = neg_abs_out.splitlines()
if len(neg_abs_expected) != len(valid_lit):
    raise SystemExit(f"expected {len(valid_lit)} neg/abs outputs, got {len(neg_abs_expected)}")
neg_abs_records = []
for tok, pair in zip(valid_lit, neg_abs_expected):
    parts = pair.split(" ")
    if len(parts) != 2 or any(any(c.isspace() for c in p) for p in parts):
        raise SystemExit(f"bad neg/abs record for {tok!r}: {pair!r}")
    neg_abs_records.append((tok, parts[0], parts[1]))

# ---------------- literal comparison / mixed arithmetic corpus ----------------
cmp_tokens = [
    "0", "-0", "0.0", "-0.0", "1", "-1", "1.0", "1.00", "1.50", "1.500",
    "0.1", "0.2", "0.30000000000000004", "10.00", "100.00", "0.000001",
    "0.0000001", "1.", "0.", "+1", "00.1", "0001", "-0001",
    "9007199254740992", "9007199254740993", "13911860366432393",
    "99999999999999999", "999999999999999999", "9223372036854775807",
    "-9223372036854775808", "123456789012345678901234567890",
    "0.12345678901234567890123456789", "1e15", "1e-5", "1e1000", "-1e1000",
    "1e-1000", "1E+1000", "9E999999999", "-9E999999999",
    "2.4703282292062327e-324", "2.4703282292062328e-324",
    "12345678901234567890.12345678901234567890",
]
pairs = [(a, b) for a in cmp_tokens for b in cmp_tokens]
pairs_json = json.dumps(pairs, separators=(",", ":"))
cmp_out = run_ref(["-rn", "--argjson", "ps", pairs_json,
                   '$ps[] | . as [$a, $b] | ($a | tonumber) as $x | ($b | tonumber) as $y | '
                   'if $x == $y then "0" elif $x < $y then "-1" else "1" end'])
cmp_expected = cmp_out.splitlines()
if len(cmp_expected) != len(pairs):
    raise SystemExit(f"expected {len(pairs)} cmp outputs, got {len(cmp_expected)}")
tok_index = {t: i for i, t in enumerate(cmp_tokens)}
cmp_records = [(tok_index[a], tok_index[b], exp)
               for (a, b), exp in zip(pairs, cmp_expected)]

mixed_out = run_ref(["-rn", "--argjson", "ps", pairs_json,
                     '$ps[] | . as [$a, $b] | ($a | tonumber) as $x | '
                     '(($b | tonumber) + 0) as $y | '
                     'if $x == $y then "0" elif $x < $y then "-1" else "1" end'])
mixed_expected = mixed_out.splitlines()
if len(mixed_expected) != len(pairs):
    raise SystemExit(f"expected {len(pairs)} mixed cmp outputs, got {len(mixed_expected)}")
mixed_records = [(tok_index[a], tok_index[b], exp)
                 for (a, b), exp in zip(pairs, mixed_expected)]

def block(records):
    return "\n".join(f"{a} {b}" for a, b in records)

def block3(records):
    return "\n".join(f"{a} {b} {c}" for a, b, c in records)

out_path = Path("src/value/corpus_tests.blood")
text = f'''// Generated by scripts/gen-value-cases.sh from .ref/jq-1.8.2; do not edit by hand.
namespace bj.value

priv const F64_CORPUS: str = """
{block(f64_records)}
"""

priv const LITERAL_CORPUS: str = """
{block(lit_records)}
"""

priv const LITERAL_F64_CORPUS: str = """
{block(lit_f64_records)}
"""

priv const LITERAL_NEG_ABS_CORPUS: str = """
{block3(neg_abs_records)}
"""

priv const CMP_TOKENS: str = """
{chr(10).join(cmp_tokens)}
"""

priv const CMP_PAIRS: str = """
{block3(cmp_records)}
"""

priv const MIXED_CMP_PAIRS: str = """
{block3(mixed_records)}
"""

priv fn parse_hex_u64(s: str) -> u64 {{
    let v: u64 = 0
    let i: u64 = 0
    while i < s.len() {{
        let b = s.byte(i)
        let d: u64 = if b >= '0' && b <= '9' {{
            (b - '0').to_u64()
        }} else if b >= 'a' && b <= 'f' {{
            (b - 'a' + 10).to_u64()
        }} else {{
            0
        }}
        v = v * 16 + d
        i += 1
    }}
    v
}}

priv fn formatted_native(x: f64) -> str fails {{ std.Malformed }} {{
    let out = std.bytes.Bytes.new()
    format_native(x, mut out)
    out.to_str()?
}}

priv fn formatted_dec(h: Heap, v: Val) -> str needs {{ bj.ffi.decnumber.DecNumber }} fails {{ ValueError, std.Malformed }} {{
    let out = std.bytes.Bytes.new()
    format_number(h, v, mut out)?
    out.to_str()?
}}

priv fn sign_str(o: Ordering) -> str {{
    match o {{
        .Less => "-1",
        .Equal => "0",
        .Greater => "1",
    }}
}}

test "native f64 formatting differential corpus ({len(f64_records)} cases from reference)" {{
    let lines = F64_CORPUS.split("\\n")
    let count: u64 = 0
    for line in lines {{
        if line.len() > 0 {{
            let parts = line.split(" ")
            let bits = parse_hex_u64(parts[0])
            let got = formatted_native(std.f64.from_bits(bits))?
            assert got == parts[1]
            count += 1
        }}
    }}
    assert count == {len(f64_records)}u64
}}

test "literal parse/format differential corpus ({len(lit_records)} cases from reference)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = Heap.new()
        let lines = LITERAL_CORPUS.split("\\n")
        let count: u64 = 0
        for line in lines {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                let tok = parts[0]
                let expected = parts[1]
                let bytes = std.bytes.of_str(tok)
                match (try num_literal(mut h, bytes)) {{
                    .Ok(v) => {{
                        assert expected != "INVALID"
                        let out = std.bytes.Bytes.new()
                        format_number(h, v, mut out)?
                        assert out.to_str()? == expected
                    }}
                    .Err(_) => {{
                        assert expected == "INVALID"
                    }}
                }}
                count += 1
            }}
        }}
        assert count == {len(lit_records)}u64
    }}
}}

test "literal to f64 differential corpus ({len(lit_f64_records)} cases from reference)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = Heap.new()
        let lines = LITERAL_F64_CORPUS.split("\\n")
        let count: u64 = 0
        for line in lines {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                let tok = parts[0]
                let expected = parts[1]
                let bytes = std.bytes.of_str(tok)
                let v = num_literal(mut h, bytes)?
                let f = num_to_f64(h, v)?
                let got = formatted_native(f)?
                assert got == expected
                count += 1
            }}
        }}
        assert count == {len(lit_f64_records)}u64
    }}
}}

test "literal neg/abs differential corpus ({len(neg_abs_records)} cases from reference)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = Heap.new()
        let lines = LITERAL_NEG_ABS_CORPUS.split("\\n")
        let count: u64 = 0
        for line in lines {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                let tok = parts[0]
                let bytes = std.bytes.of_str(tok)
                let v = num_literal(mut h, bytes)?
                let nv = num_neg(mut h, v)?
                let av = num_abs(mut h, v)?
                if num_has_literal(v) {{
                    assert num_has_literal(nv)
                    assert num_has_literal(av)
                }}
                assert formatted_dec(h, nv)? == parts[1]
                assert formatted_dec(h, av)? == parts[2]
                count += 1
            }}
        }}
        assert count == {len(neg_abs_records)}u64
    }}
}}

test "literal comparison differential corpus ({len(cmp_records)} pairs from reference)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = Heap.new()
        let vals = Vec.new<Val>()
        for line in CMP_TOKENS.split("\\n") {{
            if line.len() > 0 {{
                let bytes = std.bytes.of_str(line)
                vals.push(num_literal(mut h, bytes)?)
            }}
        }}
        let count: u64 = 0
        for line in CMP_PAIRS.split("\\n") {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                let i = std.num.parse_u64(parts[0])?
                let j = std.num.parse_u64(parts[1])?
                let expected = parts[2]
                let va = vals.get_cloned(i) ?? Val.Null
                let vb = vals.get_cloned(j) ?? Val.Null
                assert sign_str(num_cmp(h, va, vb)?) == expected
                assert equal(h, va, vb)? == (expected == "0")
                count += 1
            }}
        }}
        assert count == {len(cmp_records)}u64
    }}
}}

test "literal vs arithmetic mixed comparison corpus ({len(mixed_records)} pairs from reference)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = Heap.new()
        let vals = Vec.new<Val>()
        for line in CMP_TOKENS.split("\\n") {{
            if line.len() > 0 {{
                let bytes = std.bytes.of_str(line)
                vals.push(num_literal(mut h, bytes)?)
            }}
        }}
        let count: u64 = 0
        for line in MIXED_CMP_PAIRS.split("\\n") {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                let i = std.num.parse_u64(parts[0])?
                let j = std.num.parse_u64(parts[1])?
                let expected = parts[2]
                let va = vals.get_cloned(i) ?? Val.Null
                let vb = vals.get_cloned(j) ?? Val.Null
                let native_b = Val.Num(num_to_f64(h, vb)?)
                assert sign_str(num_cmp(h, va, native_b)?) == expected
                assert equal(h, va, native_b)? == (expected == "0")
                let rev = sign_str(num_cmp(h, native_b, va)?)
                let want_rev = if expected == "-1" {{ "1" }} else if expected == "1" {{ "-1" }} else {{ "0" }}
                assert rev == want_rev
                count += 1
            }}
        }}
        assert count == {len(mixed_records)}u64
    }}
}}
'''
out_path.write_text(text)
print(f"wrote {out_path}: {len(f64_records)} f64 cases, {len(lit_records)} literal cases, "
      f"{len(lit_f64_records)} literal->f64 cases, {len(neg_abs_records)} neg/abs cases, "
      f"{len(cmp_records)} cmp pairs, {len(mixed_records)} mixed cmp pairs")
PY
