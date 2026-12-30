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

