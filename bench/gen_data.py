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

