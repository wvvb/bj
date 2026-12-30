#!/usr/bin/env python3
"""Benchmark runner for bj vs reference jq 1.8.2.

Reads bench/workloads.txt, runs each workload against one or both engines with
interleaved repetitions, and reports median/min/MAD wall time, throughput and
(optionally) peak RSS. Output is Markdown by default, or JSON with --json.
"""

from __future__ import annotations

import argparse
import datetime as _dt
import hashlib
import json
import os
import platform
import re
import shlex
import statistics
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

BENCH_DIR = Path(__file__).resolve().parent
ROOT = BENCH_DIR.parent
DATA_DIR = BENCH_DIR / "data"
DEFAULT_MANIFEST = BENCH_DIR / "workloads.txt"
DEFAULT_REF = ROOT / ".ref" / "jq-1.8.2"
DEFAULT_OURS = ROOT / "jq"
STARTUP_DATASET = "@startup"


class BenchError(Exception):
    """Fatal harness/configuration error."""


class RunError(Exception):
    """Engine invocation failed (nonzero exit or RSS parse failure)."""


@dataclass(frozen=True)
class Workload:
    category: str
    name: str
    dataset: str
    args: tuple[str, ...]

    @property
    def is_startup(self) -> bool:
        return self.dataset == STARTUP_DATASET

    def data_path(self) -> Path:
        return DATA_DIR / self.dataset

    def input_label(self) -> str:
        return "(none)" if self.is_startup else f"bench/data/{self.dataset}"

    def display_command(self, binary: str = "jq", startup_n: int = 200) -> str:
        parts = [binary, *self.args]
        if self.is_startup:
            parts.append(f"# x{startup_n} per sample")
        else:
            parts.append(f"bench/data/{self.dataset}")
        return shlex.join(parts[: len(parts) - 1]) + " " + parts[-1] if parts else binary

    def real_args(self, binary: Path) -> list[str]:
        if self.is_startup:
            return [str(binary), *self.args]
        return [str(binary), *self.args, str(DATA_DIR / self.dataset)]


def display_path(path: Path) -> str:
    try:
        rel = path.resolve().relative_to(ROOT)
        return str(rel)
    except ValueError:
        return str(path)


def require_executable(path: Path, label: str) -> None:
    if not path.exists():
        raise BenchError(f"{label} engine not found: {path}")
    if not path.is_file():
        raise BenchError(f"{label} engine is not a regular file: {path}")
    if not os.access(path, os.X_OK):
        raise BenchError(f"{label} engine is not executable: {path}")


def load_workloads(path: Path) -> list[Workload]:
    if not path.exists():
        raise BenchError(f"workload manifest not found: {path}")
    workloads: list[Workload] = []
    seen: set[str] = set()
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not raw.strip() or raw.lstrip().startswith("#"):
            continue
        parts = raw.split("\t")
        if len(parts) != 4:
            raise BenchError(
                f"{path}:{lineno}: expected 4 tab-separated fields "
                f"(category, name, dataset, args)"
            )
        category, name, dataset, args_s = (p.strip() for p in parts)
        if not category or not name or not dataset:
            raise BenchError(f"{path}:{lineno}: empty field")
        if name in seen:
            raise BenchError(f"{path}:{lineno}: duplicate workload name {name!r}")
        seen.add(name)
        try:
            args = tuple(shlex.split(args_s))
        except ValueError as exc:
            raise BenchError(f"{path}:{lineno}: bad args quoting: {exc}") from exc
        if not args:
            raise BenchError(f"{path}:{lineno}: empty jq arguments")
        workloads.append(Workload(category=category, name=name, dataset=dataset, args=args))

    if not workloads:
        raise BenchError(f"workload manifest is empty: {path}")
    return workloads


def run_version(path: Path) -> str:
    try:
        p = subprocess.run(
            [str(path), "--version"],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=10,
        )
    except OSError as exc:
        raise BenchError(f"failed to run {path} --version: {exc}") from exc
    if p.returncode != 0:
        raise BenchError(
            f"{path} --version exited {p.returncode}: "
            f"{p.stderr.decode(errors='replace').strip()}"
        )
    out = p.stdout.decode(errors="replace").strip() or p.stderr.decode(errors="replace").strip()
    return out

