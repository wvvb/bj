#!/usr/bin/env python3
"""Deterministic benchmark dataset generator for bench/data/.

Every dataset uses a fixed seed and stable generation logic, so re-running with
--force produces byte-identical files. Generated files are ignored by git (see
bench/data/.gitignore).
"""

from __future__ import annotations

import argparse
import json
import os
import random
import sys
import time
from contextlib import contextmanager
from pathlib import Path

BENCH_DIR = Path(__file__).resolve().parent
DATA_DIR = BENCH_DIR / "data"

# Fixed seeds, one per dataset so files can be regenerated independently.
SEED_LARGE = 0xB1A001
SEED_NESTED = 0xB1A002
SEED_NDJSON = 0xB1A003
SEED_NUMBERS = 0xB1A004
SEED_STRINGS = 0xB1A005
SEED_WIDE = 0xB1A006
SEED_SMALL = 0xB1A007
SEED_SMALL_TEXT = 0xB1A008

TAGS = ["fast", "json", "cli", "alpha", "unicode", "stream", "core", "perf", "東京", "beta"]
WORDS_WITH_A = ["alpha", "beta", "gamma", "delta", "zeta", "theta", "iota"]
WORDS_NO_A = ["snow", "blue", "proto", "echo", "kilo", "x", "xyz"]
FILLER_NO_A = ["snow_blue_proto_echo_kilo_x_xyz_", "snow_blue_proto_", "echo_kilo_proto_"]
FILLER_WITH_A = ["alpha_beta_gamma_delta_zeta_", "gamma_delta_alpha_"]
FILLER_UNICODE = ["東京café_日本語_", "Üser_Café_東京_"]


@contextmanager
def atomic_text_writer(path: Path):
    """Write to a sibling temp file and replace on success."""
    tmp = path.with_name(path.name + ".tmp")
    f = tmp.open("w", encoding="utf-8", newline="\n", buffering=1024 * 1024)
    try:
        yield f
        f.flush()
        f.close()
        os.replace(tmp, path)
    except BaseException:
        try:
            f.close()
        finally:
            if tmp.exists():
                tmp.unlink()
        raise


def pad_to(rng: random.Random, prefix: str, target_chars: int, unicode_ok: bool = True) -> str:
    """Deterministically pad a string to ~target_chars characters."""
    remaining = max(0, target_chars - len(prefix))
    if remaining == 0:
        return prefix
    if unicode_ok:
        pool = FILLER_NO_A + FILLER_WITH_A + FILLER_UNICODE
    else:
        pool = FILLER_NO_A + FILLER_WITH_A
    out = [prefix]
    left = remaining
    while left > 0:
        unit = rng.choice(pool)
        if len(unit) > left:
            unit = unit[:left]
        out.append(unit)
        left -= len(unit)
    return "".join(out)


def make_name(rng: random.Random, i: int) -> str:
    """Short mostly-ASCII name with some Unicode and a mix of 'a' patterns."""
    mod = i % 97
    if mod == 0:
        return f"日本語ユーザー_{i:06d}"
    if mod == 53:
        return f"Üser_Café_{i:06d}_東京"
    r = rng.random()
    if r < 0.24:
        return f"user_{i:06d}"
    if r < 0.65:
        return f"{rng.choice(WORDS_WITH_A)}_{i:06d}_{rng.choice(WORDS_WITH_A)}"
    return f"{rng.choice(WORDS_NO_A)}_{i:06d}_{rng.choice(WORDS_NO_A)}"


def make_long_name(rng: random.Random, i: int, target_chars: int) -> str:
    """Name padded to target_chars; ~6% are fully Unicode-heavy for -a tests."""
    if i % 17 == 0:
        prefix = f"日本語ユーザー_{i:06d}_"
        return pad_to(rng, prefix, target_chars, unicode_ok=True)
    if i % 29 == 0:
        prefix = f"Üser_Café_{i:06d}_"
        return pad_to(rng, prefix, target_chars, unicode_ok=True)
    r = rng.random()
    if r < 0.22:
        prefix = f"user_{i:06d}_"
    elif r < 0.62:
        prefix = f"{rng.choice(WORDS_WITH_A)}_{i:06d}_{rng.choice(WORDS_WITH_A)}_"
    else:
        prefix = f"{rng.choice(WORDS_NO_A)}_{i:06d}_{rng.choice(WORDS_NO_A)}_"
    return pad_to(rng, prefix, target_chars, unicode_ok=True)


def make_long_record(rng: random.Random, i: int, name_chars: int = 360) -> dict:
    name = make_long_name(rng, i, name_chars)
    tags = None
    if rng.random() >= 0.12:
        tags = [rng.choice(TAGS) for _ in range(rng.randrange(5, 11))]
    note = None
    if rng.random() < 0.85:
        note = f"note_{i:06d}_" + rng.choice(FILLER_NO_A) * rng.randrange(1, 3)
    return {
        "id": i,
        "name": name,
        "active": rng.random() < 0.60,
        "score": round(rng.uniform(0.0, 100.0), 4),
        "tags": tags,
        "meta": {
            "bucket": i % 16,
            "note": note,
            "nested": {
                "flag": bool(rng.getrandbits(1)),
                "level": rng.randrange(0, 8),
                "detail": f"detail_{i % 1000:03d}",
            },
        },
    }


def gen_large_array(path: Path) -> None:
    rng = random.Random(SEED_LARGE)
    n = 32_000
    with atomic_text_writer(path) as f:
        f.write("[")
        buf: list[str] = []
        for i in range(n):
            if i:
                buf.append(",")
            rec = make_long_record(rng, i)
            buf.append(json.dumps(rec, ensure_ascii=False, separators=(",", ":")))
            if len(buf) >= 1024:
                f.write("".join(buf))
                buf.clear()
        if buf:
            f.write("".join(buf))
        f.write("]\n")


def gen_nested(path: Path) -> None:
    rng = random.Random(SEED_NESTED)
    sections = []
    for s in range(12):
        records = []
        for j in range(200):
            idx = s * 10_000 + j
            values = [
                rng.randrange(-1000, 1000) if k % 2 == 0 else round(rng.uniform(-100.0, 100.0), 3)
                for k in range(8)
            ]
            records.append(
                {
                    "id": idx,
                    "label": make_long_name(rng, idx, 820),
                    "values": values,
                    "meta": {
                        "active": rng.random() < 0.5,
                        "tags": [rng.choice(TAGS) for _ in range(rng.randrange(0, 4))],
                        "inner": {
                            "depth": {
                                "flag": bool(rng.getrandbits(1)),
                                "text": pad_to(rng, f"inner_{idx:06d}_", 860),
                                "nums": [rng.randrange(100) for _ in range(3)],
                            }
                        },
                    },
                }
            )
        sections.append({"id": s, "title": f"section_{s}", "records": records})
    catalog = {}
    for k in range(500):
        catalog[f"k_{k:04d}"] = {
            "count": rng.randrange(1000),
            "tags": [rng.choice(TAGS) for _ in range(rng.randrange(0, 3))],
            "info": {"x": rng.randrange(100), "y": round(rng.uniform(0, 1), 6)},
        }
    root = {"version": 1, "sections": sections, "catalog": catalog}
    with atomic_text_writer(path) as f:
        json.dump(root, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")


def gen_ndjson(path: Path) -> None:
    rng = random.Random(SEED_NDJSON)
    n = 49_000
    with atomic_text_writer(path) as f:
        buf: list[str] = []
        for i in range(n):
            rec = make_long_record(rng, i, name_chars=330)
            buf.append(json.dumps(rec, ensure_ascii=False, separators=(",", ":")))
            buf.append("\n")
            if len(buf) >= 2048:
                f.write("".join(buf))
                buf.clear()
        if buf:
            f.write("".join(buf))


def gen_numbers(path: Path) -> None:
    rng = random.Random(SEED_NUMBERS)
    n = 160_000
    exponents = ["e+100", "e-45", "E+120", "e-300", "e+308", "e-308"]
    with atomic_text_writer(path) as f:
        f.write("[")
        buf: list[str] = []
        for i in range(n):
            if i:
                buf.append(",")
            kind = rng.random()
            if kind < 0.25:
                v = str(rng.randrange(-(10**9), 10**9))
            elif kind < 0.45:
                digits = rng.randrange(1, 7)
                v = f"{rng.uniform(-1e6, 1e6):.{digits}f}"
            elif kind < 0.78:
                int_len = rng.randrange(28, 70)
                int_part = str(rng.randrange(1, 10)) + "".join(
                    str(rng.randrange(10)) for _ in range(int_len - 1)
                )
                frac_len = rng.randrange(12, 28)
                frac = "".join(str(rng.randrange(10)) for _ in range(frac_len))
                v = f"{int_part}.{frac}"
                if rng.random() < 0.5:
                    v = "-" + v
                if rng.random() < 0.3:
                    v += rng.choice(exponents)
            elif kind < 0.88:
                mant = f"{rng.randrange(1, 10)}.{rng.randrange(10**6, 10**7)}"
                v = mant + rng.choice(exponents)
                if rng.random() < 0.5:
                    v = "-" + v
            else:
                v = rng.choice(
                    [
                        "0",
                        "-0.0",
                        "1",
                        "-1",
                        "1e0",
                        "1E+0",
                        "2.5e-10",
                        "-3.141592653589793238462643383279",
                    ]
                )
            buf.append(v)
            if len(buf) >= 4096:
                f.write("".join(buf))
                buf.clear()
        if buf:
            f.write("".join(buf))
        f.write("]\n")


def gen_strings(path: Path) -> None:
    rng = random.Random(SEED_STRINGS)
    target = 10_000_000
    written = 0
    i = 0
    ascii_words = ["alpha", "beta", "snow", "blue", "json", "stream", "jq", "quoted", "value", "x"]
    with atomic_text_writer(path) as f:
        buf: list[str] = []
        while written < target:
            r = rng.random()
            if r < 0.50:
                nwords = rng.randrange(4, 16)
                line = f"line_{i:07d} " + " ".join(rng.choice(ascii_words) for _ in range(nwords))
            elif r < 0.72:
                line = (
                    f"ユニコード_{i:07d} 東京 café naïve résumé "
                    + rng.choice(["😀", "🚀", "λ", "Ω", "日本語"])
                )
            elif r < 0.80:
                line = ""
            elif r < 0.84:
                line = f'short_{i:07d} "quoted" and \\backslash'
            elif r < 0.998:
                line = f"plain_{i:07d}_" + "abc" * rng.randrange(1, 12)
            else:
                # Long line (~1.5-5 KB).
                reps = rng.randrange(150, 500)
                line = f"long_{i:07d}_" + ("abcdefghij" * reps)
            buf.append(line)
            buf.append("\n")
            written += len(line.encode("utf-8")) + 1
            i += 1
            if len(buf) >= 4096:
                f.write("".join(buf))
                buf.clear()
        if buf:
            f.write("".join(buf))


def gen_wide_object(path: Path) -> None:
    rng = random.Random(SEED_WIDE)
    n = 50_000
    with atomic_text_writer(path) as f:
        f.write("{")
        buf: list[str] = []
        for i in range(n):
            if i:
                buf.append(",")
            key = f"key_{i:05d}"
            val = {
                "id": i,
                "name": make_name(rng, i),
                "score": round(rng.uniform(0.0, 100.0), 4),
                "ok": bool(rng.getrandbits(1)),
                "tags": None
                if rng.random() < 0.15
                else [rng.choice(TAGS) for _ in range(rng.randrange(1, 4))],
            }
            buf.append(json.dumps(key, ensure_ascii=False))
            buf.append(":")
            buf.append(json.dumps(val, ensure_ascii=False, separators=(",", ":")))
            if len(buf) >= 2048:
                f.write("".join(buf))
                buf.clear()
        if buf:
            f.write("".join(buf))
        f.write("}\n")


def gen_deep(path: Path) -> None:
    depth = 2500
    value = '{"leaf":true}'
    for i in range(depth):
        if i % 2 == 0:
            value = "[" + value + "]"
        else:
            value = '{"n":' + value + "}"
    with atomic_text_writer(path) as f:
        f.write(value)
        f.write("\n")


def gen_small(path: Path) -> None:
    rng = random.Random(SEED_SMALL)
    seeds = [
        "alpha",
        "aaaa",
        "beta",
        "zzz",
        "日本語",
        "Üser_Café",
        "no_a_here",
        "x",
        "gamma_delta",
        "snow_blue",
        "theta_iota",
        "café_東京",
        "beta_beta_aaaa",
        "klmnop",
    ]
    records = []
    for i in range(1000):
        base = f"{seeds[i % len(seeds)]}_{i}"
        name = pad_to(rng, base, 300, unicode_ok=True)
        tags = None
        if i % 11 != 0:
            tags = [rng.choice(TAGS) for _ in range(i % 4)]
        records.append(
            {
                "id": i,
                "name": name,
                "active": i % 3 != 0,
                "score": round(rng.uniform(-10.0, 100.0), 4),
                "tags": tags,
                "meta": {
                    "bucket": i % 5,
                    "note": None if i % 7 == 0 else f"note_{i}",
                },
            }
        )
    with atomic_text_writer(path) as f:
        json.dump(records, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")


def gen_small_text(path: Path) -> None:
    rng = random.Random(SEED_SMALL_TEXT)
    lines = [
        "alpha beta gamma",
        "日本語のテキスト",
        "Üser_Café naïve",
        "",
        'quotes "here" and \\backslash',
        "a" * 200,
        "short",
    ]
    for i in range(120):
        lines.append(f"line_{i:04d} " + " ".join(rng.choice(WORDS_NO_A) for _ in range(4)))
    with atomic_text_writer(path) as f:
        f.write("\n".join(lines) + "\n")


DATASETS = [
    ("large_array.json", gen_large_array, "32000 long-record objects in an array (~20 MB)"),
    ("nested.json", gen_nested, "mixed nested object/array structure (~5 MB)"),
    ("ndjson.jsonl", gen_ndjson, "one JSON object per line (~30 MB)"),
    ("numbers.json", gen_numbers, "ints, floats, negatives, huge decimals (~5 MB)"),
    ("strings.txt", gen_strings, "raw text lines incl. Unicode/long lines for -R (~10 MB)"),
    ("wide_object.json", gen_wide_object, "JSON object with 50000 keys (~5 MB)"),
    ("deep.json", gen_deep, "alternating nested arrays/objects depth 2500 (~10 KB)"),
    ("small.json", gen_small, "1000-object array for regex/smoke workloads (~0.5 MB)"),
    ("small_text.txt", gen_small_text, "small raw text for -R smoke checks (~4 KB)"),
]


def fmt_size(n: int) -> str:
    if n >= 1024 * 1024:
        return f"{n / (1024 * 1024):.2f} MiB"
    if n >= 1024:
        return f"{n / 1024:.2f} KiB"
    return f"{n} B"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--force",
        action="store_true",
        help="regenerate datasets even if the output file already exists",
    )
    parser.add_argument(
        "--only",
        metavar="NAME",
        action="append",
        default=[],
        help="generate only the named dataset (repeatable)",
    )
    args = parser.parse_args(argv)

    DATA_DIR.mkdir(parents=True, exist_ok=True)
    only = set(args.only or [])
    selected = [d for d in DATASETS if not only or d[0] in only]
    if only and len(selected) != len(only):
        known = {d[0] for d in DATASETS}
        unknown = sorted(only - known)
        print(f"gen_data: unknown dataset(s): {', '.join(unknown)}", file=sys.stderr)
        return 2

    t0 = time.perf_counter()
    total_bytes = 0
    print(f"data dir: {DATA_DIR}")
    for name, fn, desc in selected:
        path = DATA_DIR / name
        if path.exists() and path.stat().st_size > 0 and not args.force:
            size = path.stat().st_size
            total_bytes += size
            print(f"skip   {name:<18} {fmt_size(size):>12}  (exists; use --force to regenerate)  {desc}")
            continue
        ts = time.perf_counter()
        fn(path)
        size = path.stat().st_size
        total_bytes += size
        dt = time.perf_counter() - ts
        print(f"write  {name:<18} {fmt_size(size):>12}  {dt:5.2f}s  {desc}")

    elapsed = time.perf_counter() - t0
    print(f"total  {len(selected)} dataset(s), {fmt_size(total_bytes)} in {elapsed:.2f}s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
