#!/usr/bin/env python3
"""Deterministic benchmark dataset generator for bench/data/.

Every dataset uses a fixed seed and stable generation logic, so re-running with
--force produces byte-identical files. Generated files are ignored by git (see
bench/data/.gitignore).
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

from gen_data_sets import DATASETS

BENCH_DIR = Path(__file__).resolve().parent
DATA_DIR = BENCH_DIR / "data"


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
