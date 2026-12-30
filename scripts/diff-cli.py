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

    @property
    def test_id(self) -> str:
        return f"{self.category}/{self.name}"


@dataclass
class RunResult:
    stdout: bytes
    stderr: bytes
    returncode: int | None
    timed_out: bool
    launch_error: str | None

    @property
    def status_text(self) -> str:
        if self.timed_out:
            return "TIMEOUT"
        if self.launch_error is not None:
            return "LAUNCH_ERROR"
        assert self.returncode is not None
        if self.returncode < 0:
            return f"signal {-self.returncode}"
        return str(self.returncode)


def load_blob(spec: Any, where: str) -> bytes:
    if isinstance(spec, str):
        return spec.encode("utf-8")
    if not isinstance(spec, dict):
        raise HarnessError(f"{where}: content must be a string or object")
    allowed = {"text", "base64", "fixture"}
    extra = set(spec) - allowed
    if extra:
        raise HarnessError(f"{where}: unknown content field(s): {sorted(extra)}")
    present = [key for key in allowed if key in spec]
    if len(present) != 1:
        raise HarnessError(f"{where}: specify exactly one of text/base64/fixture")
    key = present[0]
    value = spec[key]
    if not isinstance(value, str):
        raise HarnessError(f"{where}: {key} must be a string")
    if key == "text":
        return value.encode("utf-8")
    if key == "base64":
        try:
            return base64.b64decode(value, validate=True)
        except Exception as exc:  # binascii.Error is an Exception subclass
            raise HarnessError(f"{where}: invalid base64: {exc}") from exc
    fixture_path = (FIXTURES_DIR / value).resolve()
    try:
        fixture_path.relative_to(FIXTURES_DIR.resolve())
    except ValueError as exc:
        raise HarnessError(f"{where}: fixture path escapes fixtures/: {value}") from exc
    if not fixture_path.is_file():
        raise HarnessError(f"{where}: fixture not found: {value}")
    return fixture_path.read_bytes()


def parse_mode(value: Any, where: str) -> int:
    if isinstance(value, bool):
        raise HarnessError(f"{where}: mode must be an octal string like \"0644\"")
    if isinstance(value, int):
        mode = value
    elif isinstance(value, str):
        try:
            mode = int(value, 8)
        except ValueError as exc:
            raise HarnessError(f"{where}: invalid octal mode {value!r}") from exc
    else:
        raise HarnessError(f"{where}: mode must be an octal string")
    if mode < 0 or mode > 0o777:
        raise HarnessError(f"{where}: mode out of range: {value!r}")
    return mode


