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


