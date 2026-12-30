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

# ---------------- printer modes ----------------
# (name, ref args, Blood PrintOptions field literal or constructor expr)
modes = [
    ("compact", ["-c", "."],
     "bj.json.PrintOptions { pretty: false, indent: 2, tab: false, sort_keys: false, ascii_only: false }"),
]
modes.append(("pretty2", ["--indent", "2", "."],
              "bj.json.PrintOptions { pretty: true, indent: 2, tab: false, sort_keys: false, ascii_only: false }"))
for n in range(8):
    modes.append((f"indent{n}", ["--indent", str(n), "."],
                  f"bj.json.PrintOptions {{ pretty: true, indent: {n}, tab: false, sort_keys: false, ascii_only: false }}"))
modes.extend([
    ("tab", ["--tab", "."],
     "bj.json.PrintOptions.tabbed()"),
    ("indent-1", ["--indent", "-1", "."],
     "bj.json.PrintOptions.from_indent(-1)"),
    ("compact-sort", ["-c", "-S", "."],
     "bj.json.PrintOptions { pretty: false, indent: 2, tab: false, sort_keys: true, ascii_only: false }"),
    ("pretty2-sort", ["--indent", "2", "-S", "."],
     "bj.json.PrintOptions { pretty: true, indent: 2, tab: false, sort_keys: true, ascii_only: false }"),
    ("compact-ascii", ["-c", "-a", "."],
     "bj.json.PrintOptions { pretty: false, indent: 2, tab: false, sort_keys: false, ascii_only: true }"),
    ("pretty2-ascii", ["--indent", "2", "-a", "."],
     "bj.json.PrintOptions { pretty: true, indent: 2, tab: false, sort_keys: false, ascii_only: true }"),
    ("compact-sort-ascii", ["-c", "-S", "-a", "."],
     "bj.json.PrintOptions { pretty: false, indent: 2, tab: false, sort_keys: true, ascii_only: true }"),
    ("pretty3-sort-ascii", ["--indent", "3", "-S", "-a", "."],
     "bj.json.PrintOptions { pretty: true, indent: 3, tab: false, sort_keys: true, ascii_only: true }"),
    ("tab-sort", ["--tab", "-S", "."],
     "bj.json.PrintOptions { pretty: true, indent: 0, tab: true, sort_keys: true, ascii_only: false }"),
])
MODE_COUNT = len(modes)

def hx(b):
    return b.hex() if b else "-"

valid_lines = []
for inp in valid:
    outs = []
    for name, args, _ in modes:
        rc, out, err = run_ref(args, inp)
        if rc != 0 or err:
            raise SystemExit(f"valid input {inp!r} failed mode {name}: rc={rc} err={err!r}")
        outs.append(hx(out))
    valid_lines.append(hx(inp) + " " + " ".join(outs))

# ---------------- invalid corpus inputs ----------------
invalid = [
    # BOM failures / malformed prefix
    b"\xef\xbb1", b"\xef1", b"\xef\xbb\xbf\xef\xbb\xbf1",
    b"\xef\xbb\xbf \xef\xbb\xbf1",
    # token/literal forms
    b"\x00", b" \x00", b"true\x00", b"nu\x00ll", b"tru", b"fals",
    b"nul", b"nullx", b"truex", b"falsex", b"'x'", b"'", b"t", b"f", b"n",
    # numeric rejections
    b"1e", b"1e+", b"1e-", b"-", b"+", b".", b"NaN1", b"NaN10",
    b"1..2", b"1.2.3", b"0x10", b"1_0", b"1a", b"1e+2.3", b"01x",
    # values before error / top-level separators
    b"1 x", b"1,2", b"1]", b"1}", b"1:", b"1[", b"1 2 x",
    # structure errors
    b"[", b"{", b"]", b"}", b"[]]", b"{}}", b"[}", b"{]", b"[1,]",
    b"[1", b"[1,2", b'{"a":1,}', b'{"a":}', b'{"a"', b'{"a":',
    b'{"a":1', b'{"a",}', b'{"a":1:}', b'{"a"::1}', b'{"a":1 "b":2}',
    b'{"a":1,2}', b'{"a"}', b"[1 2]", b"[1,2 3]", b'{"a":1,"b":2,}',
    b"{,}", b'{"a":1}}', b"[[[]]", b'{"a":[1,2}', b'{"a":1]', b"[1}",
    b'{"a":[}', b"[1:2]", b'{"a" 1}', b"[1,2,3]]", b'{"a":1,"b"}',
    b'{"a":1,"b":}', b'{"a":1,"b":2}}',
    # string errors
    b'"a\x01b"', b'"a\x00b"', b'"a\nb"', b'"a\\q"', b'"a\\u12"',
    b'"a\\u12g4"', b'"\\uD800"', b'"\\uD800\\u0041"',
    b'"\\uD800\\uZZZZ"', b'"\\uD800\\u12"', b'"abc', b'"abc\\',
    b'"ab\ncd', b'"a\\', b'"a\x1fb"', b'"abc\x00"',
    b'"\\uD800\\uDC00x"',  # valid pair actually; moved below if valid
    # whitespace / UTF-8 column handling
    b"\x0c1", b"\x0b1", b"1\x0c2", b"[1\x0c,2]", b"[\xc2\xa01]",
    # newline/CR/tab error positions
    b"1e\n", b"[\n1 2]", b"1e\r", b"1e\t", b"\n\n  x",
    b'"\xc3\xa9" x',
]
# Some entries above may actually be valid; classify automatically and keep
# only real parse-error cases (e.g. exactly-paired surrogate).
valid_extra = []
invalid_clean = []
for inp in invalid:
    if inp in seen:
        continue
    rc, out, err = run_ref(["-c", "."], inp)
    if rc == 0 and not err:
        seen.add(inp)
        valid_extra.append(inp)
    else:
        invalid_clean.append(inp)
# Deduplicate invalid_clean preserving order
seen_inv = set()
invalid_dedup = []
for inp in invalid_clean:
    if inp not in seen_inv:
        seen_inv.add(inp)
        invalid_dedup.append(inp)
invalid = invalid_dedup

# Append any accidentally-valid cases to valid corpus and regenerate their lines.
for inp in valid_extra:
    outs = []
    for name, args, _ in modes:
        rc, out, err = run_ref(args, inp)
        if rc != 0 or err:
            raise SystemExit(f"valid input {inp!r} failed mode {name}: rc={rc} err={err!r}")
        outs.append(hx(out))
    valid.append(inp)
    valid_lines.append(hx(inp) + " " + " ".join(outs))

err_re = re.compile(r'^jq: parse error: (.*)$')
pos_eof_re = re.compile(r'^(.*) at EOF at line (\d+), column (\d+)$')
pos_re = re.compile(r'^(.*) at line (\d+), column (\d+)$')

invalid_lines = []
for inp in invalid:
    rc, out, err = run_ref(["-c", "."], inp)
    if rc == 0 or not err.startswith(b"jq: parse error: "):
        raise SystemExit(f"invalid input {inp!r} did not produce parse error: rc={rc} out={out!r} err={err!r}")
    stderr_text = err.decode('utf-8')
    lines = stderr_text.splitlines()
    if len(lines) != 1:
        raise SystemExit(f"unexpected stderr for {inp!r}: {stderr_text!r}")
    m = err_re.match(lines[0])
    if not m:
        raise SystemExit(f"bad stderr format for {inp!r}: {lines[0]!r}")
    full = m.group(1)
    if full == "Malformed BOM":
        base, line, col, has_pos, at_eof = full, 1, 0, False, False
    else:
        me = pos_eof_re.match(full)
        if me:
            base, line, col, has_pos, at_eof = me.group(1), int(me.group(2)), int(me.group(3)), True, True
        else:
            mp = pos_re.match(full)
            if not mp:
                raise SystemExit(f"cannot parse error location {full!r} for {inp!r}")
            base, line, col, has_pos, at_eof = mp.group(1), int(mp.group(2)), int(mp.group(3)), True, False
    record = " ".join([
        hx(inp),
        hx(out),
        hx(base.encode('utf-8')),
        hx(full.encode('utf-8')),
        format(line, 'x'),
        format(col, 'x'),
        '1' if has_pos else '0',
        '1' if at_eof else '0',
    ])
    invalid_lines.append(record)

# ---------------- generated Blood file ----------------
options_branches = []
for i, (name, args, expr) in enumerate(modes):
    prefix = "if" if i == 0 else "} else if"
    if i == 0:
        options_branches.append(f"    if mode == {i}u64 {{")
    else:
        options_branches.append(f"    {prefix} mode == {i}u64 {{")
    options_branches.append(f"        {expr}")
options_branches.append("    } else {")
options_branches.append(f"        {modes[-1][2]}")
options_branches.append("    }")
options_fn = "\n".join(options_branches)

code = f'''// Generated by scripts/gen-json-cases.sh from .ref/jq-1.8.2; do not edit by hand.
namespace bj.json

priv const VALID_CORPUS: str = """
{chr(10).join(valid_lines)}
"""

priv const ERROR_CORPUS: str = """
{chr(10).join(invalid_lines)}
"""

priv fn corpus_hex_digit(c: u8) -> u8 {{
    if c >= '0' && c <= '9' {{
        c - '0'
    }} else if c >= 'a' && c <= 'f' {{
        c - 'a' + 10
    }} else {{
        c - 'A' + 10
    }}
}}

priv fn corpus_unhex(s: str) -> std.bytes.Bytes {{
    if s == "-" {{
        return std.bytes.Bytes.new()
    }}
    let out = std.bytes.Bytes.with_capacity(s.len() / 2)
    let i: u64 = 0
    while i + 1 < s.len() {{
        let hi = corpus_hex_digit(s.byte(i))
        let lo = corpus_hex_digit(s.byte(i + 1))
        out.push_byte((hi << 4) | lo)
        i += 2
    }}
    out
}}

priv fn corpus_hex_u64(s: str) -> u64 {{
    let v: u64 = 0
    let i: u64 = 0
    while i < s.len() {{
        v = v * 16 + corpus_hex_digit(s.byte(i)).to_u64()
        i += 1
    }}
    v
}}

priv fn corpus_options(mode: u64) -> bj.json.PrintOptions {{
{options_fn}
}}

priv struct CorpusParseResult {{
    out: std.bytes.Bytes
    has_error: bool
    error_message: str
    error_jq: str
    error_line: u64
    error_column: u64
    error_offset: u64
    error_at_eof: bool
    error_has_pos: bool
}}

priv fn corpus_parse_chunked(
    mut h: bj.value.Heap,
    input_bytes: std.bytes.Bytes,
    strategy: u8,
    opts: bj.json.PrintOptions,
) -> CorpusParseResult needs {{ bj.ffi.decnumber.DecNumber }} fails {{ bj.value.ValueError }} {{
    let p = Parser.new()
    let out = std.bytes.Bytes.new()
    let has_error = false
    let emsg = ""
    let ejq = ""
    let eline: u64 = 0
    let ecol: u64 = 0
    let eoff: u64 = 0
    let eeof = false
    let ehpos = false
    let n = input_bytes.len()
    let pos: u64 = 0
    let chunk_idx: u64 = 0
    let feed_done = false
    let did_finish = false
    let stopped = false
    while !stopped {{
        if !feed_done {{
            let start = if strategy == 0 {{ 0 }} else {{ pos }}
            let size: u64 = 1
            if strategy == 2 {{
                let pattern: [u64; 7] = [1, 2, 3, 5, 7, 11, 4]
                size = pattern[chunk_idx % 7]
            }}
            let end = if strategy == 0 {{
                n
            }} else if pos + size > n {{
                n
            }} else {{
                pos + size
            }}
            p.feed(input_bytes.view_of()[start..end])
            pos = end
            chunk_idx += 1
            if strategy == 0 || pos >= n {{
                feed_done = true
            }}
        }} else if !did_finish {{
            p.finish()
            did_finish = true
        }}
        let draining = true
        while draining {{
            match p.next(mut h) {{
                .Value(v) => {{
                    dump(h, v, opts, mut out)?
                    out.push_byte('\\n')
                }}
                .NeedMore => {{
                    draining = false
                    if did_finish {{
                        stopped = true
                    }}
                }}
                .Error(e) => {{
                    has_error = true
                    emsg = e.message.clone()
                    ejq = e.jq_message()
                    eline = e.line
                    ecol = e.column
                    eoff = e.offset
                    eeof = e.at_eof
                    ehpos = e.has_position
                    draining = false
                    stopped = true
                }}
                .Eof => {{
                    draining = false
                    stopped = true
                }}
            }}
        }}
    }}
    CorpusParseResult {{
        out,
        has_error,
        error_message: emsg,
        error_jq: ejq,
        error_line: eline,
        error_column: ecol,
        error_offset: eoff,
        error_at_eof: eeof,
        error_has_pos: ehpos,
    }}
}}

test "json valid parse+serialize differential corpus ({len(valid)} cases x {MODE_COUNT} modes)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = bj.value.Heap.new()
        let lines = VALID_CORPUS.split("\\n")
        let count: u64 = 0
        for line in lines {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                assert parts.len() == {MODE_COUNT + 1}u64
                let input_b = corpus_unhex(parts[0])
                let p = Parser.new()
                p.feed(input_b.view_of())
                p.finish()
                let vals = Vec.new<bj.value.Val>()
                let done = false
                while !done {{
                    match p.next(mut h) {{
                        .Value(v) => vals.push(v),
                        .Eof => done = true,
                        .Error(_) => {{
                            assert false
                            done = true
                        }}
                        .NeedMore => {{
                            assert false
                            done = true
                        }}
                    }}
                }}
                let m: u64 = 0
                while m < {MODE_COUNT}u64 {{
                    let opts = corpus_options(m)
                    let out = std.bytes.Bytes.new()
                    for v in vals {{
                        dump(h, v, opts, mut out)?
                        out.push_byte('\\n')
                    }}
                    let exp = corpus_unhex(parts[1 + m])
                    assert out.view_of() == exp.view_of()
                    m += 1
                }}
                count += 1
            }}
        }}
        assert count == {len(valid)}u64
    }}
}}

test "json valid corpus chunked feeding ({len(valid)} cases, 1-byte and varied)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = bj.value.Heap.new()
        let lines = VALID_CORPUS.split("\\n")
        let count: u64 = 0
        for line in lines {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                let input_b = corpus_unhex(parts[0])
                let expected = corpus_unhex(parts[1])
                let s: u8 = 1
                while s <= 2 {{
                    let res = corpus_parse_chunked(mut h, input_b, s, corpus_options(0))?
                    assert !res.has_error
                    assert res.out.view_of() == expected.view_of()
                    s += 1
                }}
                count += 1
            }}
        }}
        assert count == {len(valid)}u64
    }}
}}

test "json invalid parse error differential corpus ({len(invalid)} cases x 3 strategies)" {{
    provide {{ bj.ffi.decnumber.DecNumber }} {{
        let h = bj.value.Heap.new()
        let lines = ERROR_CORPUS.split("\\n")
        let count: u64 = 0
        for line in lines {{
            if line.len() > 0 {{
                let parts = line.split(" ")
                assert parts.len() == 8u64
                let input_b = corpus_unhex(parts[0])
                let expected_out = corpus_unhex(parts[1])
                let expected_base = corpus_unhex(parts[2]).to_str()?
                let expected_full = corpus_unhex(parts[3]).to_str()?
                let expected_line = corpus_hex_u64(parts[4])
                let expected_col = corpus_hex_u64(parts[5])
                let expected_has_pos = corpus_hex_u64(parts[6]) != 0
                let expected_eof = corpus_hex_u64(parts[7]) != 0
                let s: u8 = 0
                while s <= 2 {{
                    let res = corpus_parse_chunked(mut h, input_b, s, corpus_options(0))?
                    assert res.has_error
                    assert res.out.view_of() == expected_out.view_of()
                    assert res.error_message == expected_base
                    assert res.error_jq == expected_full
                    assert res.error_line == expected_line
                    assert res.error_column == expected_col
                    assert res.error_has_pos == expected_has_pos
                    assert res.error_at_eof == expected_eof
                    s += 1
                }}
                count += 1
            }}
        }}
        assert count == {len(invalid)}u64
    }}
}}
'''
out_path = Path("src/json/corpus_tests.blood")
out_path.write_text(code)
print(f"wrote {out_path}: {len(valid)} valid cases x {MODE_COUNT} modes, {len(invalid)} invalid cases")
PY
