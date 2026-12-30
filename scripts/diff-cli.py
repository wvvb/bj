#!/usr/bin/env python3
"""Differential CLI test harness for the Blood jq rewrite.

Each case is run twice against the same isolated fixtures: once with the
candidate binary and once with the reference jq. stdout, stderr, exit status,
and the final cwd file tree are compared. Case inputs are defined in
tests/cli/cases/*.jsonl; no expected outputs are stored.
"""

from __future__ import annotations

import argparse
import base64
import difflib
import json
import os
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Any


SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
CASES_DIR = REPO_ROOT / "tests" / "cli" / "cases"
FIXTURES_DIR = REPO_ROOT / "tests" / "cli" / "fixtures"

BASELINE_PATH = "/usr/bin:/bin:/usr/sbin:/sbin"
DEFAULT_TIMEOUT_MS = 10_000
ALLOWED_CASE_KEYS = {
    "name",
    "args",
    "stdin",
    "files",
    "env",
    "timeout_ms",
    "check_only",
    "skip",
    "description",
}


class HarnessError(Exception):
    pass


@dataclass(frozen=True)
class FileSpec:
    data: bytes
    mode: int


@dataclass(frozen=True)
class Case:
    category: str
    name: str
    args: tuple[str, ...]
    stdin: bytes
    files: dict[str, FileSpec]
    env: dict[str, str | None]
    timeout_ms: int | None
    check_only: bool
    skip_reason: str | None
    description: str | None

