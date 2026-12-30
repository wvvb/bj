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


def validate_rel_path(path: str, where: str) -> str:
    if not isinstance(path, str) or not path:
        raise HarnessError(f"{where}: path must be a non-empty string")
    if "\x00" in path:
        raise HarnessError(f"{where}: path contains NUL")
    pure = PurePosixPath(path)
    if pure.is_absolute() or path.startswith("/"):
        raise HarnessError(f"{where}: path must be relative: {path!r}")
    if any(part in ("", ".", "..") for part in pure.parts):
        raise HarnessError(f"{where}: path must not contain '.' or '..': {path!r}")
    return pure.as_posix()


def parse_file_spec(spec: Any, where: str) -> FileSpec:
    if isinstance(spec, str):
        return FileSpec(spec.encode("utf-8"), 0o644)
    if not isinstance(spec, dict):
        raise HarnessError(f"{where}: file content must be a string or object")
    extra = set(spec) - {"text", "base64", "fixture", "mode"}
    if extra:
        raise HarnessError(f"{where}: unknown file field(s): {sorted(extra)}")
    mode = parse_mode(spec["mode"], where) if "mode" in spec else 0o644
    content_spec = {k: v for k, v in spec.items() if k != "mode"}
    if not content_spec:
        raise HarnessError(f"{where}: file needs text, base64, or fixture content")
    return FileSpec(load_blob(content_spec, where), mode)


def parse_skip(data: dict[str, Any], where: str) -> str | None:
    if "skip" not in data:
        return None
    value = data["skip"]
    if value is False:
        return None
    if value is True:
        return "skipped"
    if isinstance(value, str) and value:
        return value
    raise HarnessError(f"{where}: skip must be false, true, or a non-empty reason string")


def parse_case(data: Any, category: str, where: str) -> Case:
    if not isinstance(data, dict):
        raise HarnessError(f"{where}: case must be a JSON object")
    extra = set(data) - ALLOWED_CASE_KEYS
    if extra:
        raise HarnessError(f"{where}: unknown field(s): {sorted(extra)}")
    name = data.get("name")
    if not isinstance(name, str) or not name:
        raise HarnessError(f"{where}: name must be a non-empty string")
    if any(ch in name for ch in ("/", "\\", "\x00")) or name.strip() != name:
        raise HarnessError(f"{where}: invalid case name {name!r}")
    args = data.get("args")
    if not isinstance(args, list) or not all(isinstance(a, str) for a in args):
        raise HarnessError(f"{where}: args must be an array of strings")
    if any("\x00" in a for a in args):
        raise HarnessError(f"{where}: argv cannot contain NUL")

    stdin = load_blob(data["stdin"], f"{where}: stdin") if "stdin" in data else b""

    files: dict[str, FileSpec] = {}
    raw_files = data.get("files", {})
    if not isinstance(raw_files, dict):
        raise HarnessError(f"{where}: files must be an object")
    for raw_path, spec in raw_files.items():
        rel = validate_rel_path(raw_path, f"{where}: files")
        files[rel] = parse_file_spec(spec, f"{where}: files[{rel!r}]")
    # Reject a file/symlink path conflicting with a parent directory entry.
    for path in files:
        parts = PurePosixPath(path).parts
        for i in range(1, len(parts)):
            prefix = "/".join(parts[:i])
            if prefix in files:
                raise HarnessError(f"{where}: file path {path!r} is under file {prefix!r}")

    env: dict[str, str | None] = {}
    raw_env = data.get("env", {})
    if not isinstance(raw_env, dict):
        raise HarnessError(f"{where}: env must be an object")
    for key, value in raw_env.items():
        if not isinstance(key, str) or not key or "=" in key or "\x00" in key:
            raise HarnessError(f"{where}: invalid env variable name {key!r}")
        if value is not None and not isinstance(value, str):
            raise HarnessError(f"{where}: env[{key!r}] must be a string or null")
        if value is not None and "\x00" in value:
            raise HarnessError(f"{where}: env[{key!r}] contains NUL")
        env[key] = value

    timeout_ms = data.get("timeout_ms")
    if timeout_ms is not None:
        if isinstance(timeout_ms, bool) or not isinstance(timeout_ms, int) or timeout_ms <= 0:
            raise HarnessError(f"{where}: timeout_ms must be a positive integer")

    check_only = data.get("check_only", False)
    if not isinstance(check_only, bool):
        raise HarnessError(f"{where}: check_only must be a boolean")

    description = data.get("description")
    if description is not None and not isinstance(description, str):
        raise HarnessError(f"{where}: description must be a string")

    return Case(
        category=category,
        name=name,
        args=tuple(args),
        stdin=stdin,
        files=files,
        env=env,
        timeout_ms=timeout_ms,
        check_only=check_only,
        skip_reason=parse_skip(data, where),
        description=description,
    )


def load_cases() -> list[Case]:
    if not CASES_DIR.is_dir():
        raise HarnessError(f"cases directory not found: {CASES_DIR}")
    cases: list[Case] = []
    seen: set[str] = set()
    manifests = sorted(CASES_DIR.glob("*.jsonl"))
    if not manifests:
        raise HarnessError(f"no *.jsonl case manifests found in {CASES_DIR}")
    for manifest in manifests:
        category = manifest.stem
        text = manifest.read_text(encoding="utf-8")
        for lineno, raw_line in enumerate(text.splitlines(), 1):
            if not raw_line.strip():
                continue
            where = f"{manifest.relative_to(REPO_ROOT)}:{lineno}"
            try:
                data = json.loads(raw_line)
            except json.JSONDecodeError as exc:
                raise HarnessError(f"{where}: invalid JSON: {exc}") from exc
            case = parse_case(data, category, where)
            if case.test_id in seen:
                raise HarnessError(f"{where}: duplicate case {case.test_id!r}")
            seen.add(case.test_id)
            cases.append(case)
    return cases


def resolve_binary(value: str, label: str) -> Path:
    path = Path(value).expanduser()
    if not path.is_absolute():
        path = Path.cwd() / path
    path = path.resolve()
    if not path.exists():
        raise HarnessError(
            f"{label} binary not found: {path}\n"
            f"  pass --{label} PATH or build it first"
        )
    if not path.is_file():
        raise HarnessError(f"{label} binary is not a regular file: {path}")
    if not os.access(path, os.X_OK):
        raise HarnessError(f"{label} binary is not executable: {path}")
    return path


def materialize_files(cwd: Path, files: dict[str, FileSpec]) -> None:
    for rel, spec in sorted(files.items()):
        dest = cwd / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        with open(dest, "wb") as fh:
            fh.write(spec.data)
        os.chmod(dest, spec.mode)


def execute(
    binary: Path,
    args: tuple[str, ...],
    cwd: Path,
    env: dict[str, str],
    stdin_path: Path,
    stdout_path: Path,
    stderr_path: Path,
    timeout_ms: int,
) -> RunResult:
    stdout_path.parent.mkdir(parents=True, exist_ok=True)
    with (
        open(stdin_path, "rb") as stdin_fh,
        open(stdout_path, "wb") as stdout_fh,
        open(stderr_path, "wb") as stderr_fh,
    ):
        try:
            proc = subprocess.Popen(
                [str(binary), *args],
                cwd=str(cwd),
                env=env,
                stdin=stdin_fh,
                stdout=stdout_fh,
                stderr=stderr_fh,
                start_new_session=True,
            )
        except OSError as exc:
            return RunResult(
                stdout=b"",
                stderr=b"",
                returncode=None,
                timed_out=False,
                launch_error=f"{type(exc).__name__}: {exc}",
            )
        timed_out = False
        try:
            returncode = proc.wait(timeout=timeout_ms / 1000.0)
        except subprocess.TimeoutExpired:
            timed_out = True
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError):
                try:
                    proc.kill()
                except ProcessLookupError:
                    pass
            try:
                returncode = proc.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                try:
                    proc.kill()
                except ProcessLookupError:
                    pass
                returncode = proc.wait()
    return RunResult(
        stdout=stdout_path.read_bytes(),
        stderr=stderr_path.read_bytes(),
        returncode=returncode,
        timed_out=timed_out,
        launch_error=None,
    )


def snapshot_tree(root: Path) -> dict[str, tuple[Any, ...]]:
    """Snapshot regular files, symlinks, and directories below root."""
    entries: dict[str, tuple[Any, ...]] = {}
    if not root.exists():
        return entries
    for dirpath, dirnames, filenames in os.walk(root, topdown=True, followlinks=False):
        dirnames.sort()
        filenames.sort()
        base = Path(dirpath)
        for dirname in dirnames:
            path = base / dirname
            rel = path.relative_to(root).as_posix()
            if path.is_symlink():
                entries[rel] = ("symlink", os.readlink(path))
            else:
                entries[rel] = ("dir",)
        for filename in filenames:
            path = base / filename
            rel = path.relative_to(root).as_posix()
            try:
                st = path.lstat()
            except OSError as exc:
                entries[rel] = ("unstatable", exc.errno)
                continue
            if stat.S_ISLNK(st.st_mode):
                entries[rel] = ("symlink", os.readlink(path))
            elif stat.S_ISREG(st.st_mode):
                mode = st.st_mode & 0o777
                try:
                    data = path.read_bytes()
                    content: tuple[Any, ...] = ("bytes", data)
                except OSError as exc:
                    content = ("unreadable", exc.errno, st.st_size)
                entries[rel] = ("file", mode, content)
            else:
                entries[rel] = ("other", stat.S_IFMT(st.st_mode))
    return entries


def first_diff_info(a: bytes, b: bytes) -> tuple[int, int, int]:
    limit = min(len(a), len(b))
    offset = 0
    while offset < limit and a[offset] == b[offset]:
        offset += 1
    prefix = a[:offset]
    line = prefix.count(b"\n") + 1
    last_nl = prefix.rfind(b"\n")
    column = offset - last_nl
    return offset, line, column


def is_text_bytes(data: bytes) -> bool:
    if b"\x00" in data:
        return False
    try:
        data.decode("utf-8")
    except UnicodeDecodeError:
        return False
    return True


def escape_line(line: str, max_chars: int = 220) -> str:
    out: list[str] = []
    for ch in line:
        code = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == "\t":
            out.append("\\t")
        elif code < 0x20 or code == 0x7F or 0x80 <= code <= 0x9F:
            if code <= 0xFF:
                out.append(f"\\x{code:02x}")
            else:
                out.append(f"\\u{code:04x}")
        else:
            out.append(ch)
    rendered = "".join(out)
    if len(rendered) > max_chars:
        return rendered[:max_chars] + f"... (+{len(rendered) - max_chars} chars)"
    return rendered


def format_hex_window(data: bytes, offset: int, width: int = 64) -> str:
    if not data:
        return "<empty>"
    start = max(0, offset - 16)
    if start >= len(data):
        start = max(0, len(data) - width)
    end = min(len(data), start + width)
    chunk = data[start:end]
    hex_bytes = " ".join(f"{byte:02x}" for byte in chunk)
    ascii_bytes = "".join(chr(byte) if 0x20 <= byte < 0x7F else "." for byte in chunk)
    return f"offset 0x{start:04x}: {hex_bytes}\n                 ascii: {ascii_bytes}"


def render_byte_diff(label: str, a: bytes, b: bytes, indent: str = "  ") -> str:
    offset, line, column = first_diff_info(a, b)
    lines = [
        f"{indent}{label} differs: ours={len(a)} bytes, ref={len(b)} bytes; "
        f"first diff at byte {offset} (line {line}, col {column})"
    ]
    detail_indent = indent + "    "
    if is_text_bytes(a) and is_text_bytes(b):
        a_lines = a.decode("utf-8").splitlines()
        b_lines = b.decode("utf-8").splitlines()
        diff = list(
            difflib.unified_diff(
                a_lines, b_lines, fromfile="ours", tofile="ref", lineterm="", n=2
            )
        )
        if not diff:
            # Bytes differ only in trailing newline handling; splitlines() hides it.
            lines.append(
                f"{detail_indent}(difference is line-ending/trailing-newline only)"
            )
            lines.append(f"{detail_indent}ours: {escape_line(a.decode('utf-8'))}")
            lines.append(f"{detail_indent}ref:  {escape_line(b.decode('utf-8'))}")
            return "\n".join(lines)
        max_lines = 18
        truncated = len(diff) > max_lines
        for diff_line in diff[:max_lines]:
            if diff_line.startswith(("---", "+++", "@@")):
                lines.append(detail_indent + diff_line[:240])
            else:
                marker = diff_line[:1]
                payload = diff_line[1:]
                lines.append(detail_indent + marker + escape_line(payload))
        if truncated:
            lines.append(detail_indent + f"... ({len(diff) - max_lines} diff lines truncated)")
        return "\n".join(lines)

    lines.append(f"{detail_indent}ours (hex/ascii window around diff):")
    for piece in format_hex_window(a, offset).splitlines():
        lines.append(detail_indent + "  " + piece)
    lines.append(f"{detail_indent}ref (hex/ascii window around diff):")
    for piece in format_hex_window(b, offset).splitlines():
        lines.append(detail_indent + "  " + piece)
    return "\n".join(lines)


def render_tree_diff(
    ours: dict[str, tuple[Any, ...]], ref: dict[str, tuple[Any, ...]]
) -> str:
    lines: list[str] = []
    for rel in sorted(set(ours) | set(ref)):
        if rel not in ref:
            entry = ours[rel]
            desc = entry[0]
            if entry[0] == "file" and entry[2][0] == "bytes":
                desc += f", {len(entry[2][1])} bytes"
            lines.append(f"  file tree: extra in ours: {rel} ({desc})")
        elif rel not in ours:
            entry = ref[rel]
            desc = entry[0]
            if entry[0] == "file" and entry[2][0] == "bytes":
                desc += f", {len(entry[2][1])} bytes"
            lines.append(f"  file tree: missing in ours: {rel} ({desc})")
        elif ours[rel] != ref[rel]:
            o = ours[rel]
            r = ref[rel]
            if o[0] != r[0]:
                lines.append(f"  file tree: type changed: {rel} (ours={o[0]}, ref={r[0]})")
            elif o[0] == "file":
                o_mode, o_content = o[1], o[2]
                r_mode, r_content = r[1], r[2]
                if o_content != r_content:
                    if o_content[0] == "bytes" and r_content[0] == "bytes":
                        block = render_byte_diff(
                            f"file {rel}", o_content[1], r_content[1], indent=""
                        )
                        lines.extend("  " + line for line in block.splitlines())
                    else:
                        lines.append(
                            f"  file tree: content changed: {rel} "
                            f"(ours={o_content[0]}, ref={r_content[0]})"
                        )
                if o_mode != r_mode:
                    lines.append(
                        f"  file tree: mode changed: {rel} "
                        f"(ours={o_mode:#o}, ref={r_mode:#o})"
                    )
            else:
                lines.append(f"  file tree: changed: {rel} (ours={o}, ref={r})")
    return "\n".join(lines)


def build_env(case: Case, shared_home: Path) -> dict[str, str]:
    env = {
        "PATH": BASELINE_PATH,
        "HOME": str(shared_home),
        "LC_ALL": "C",
        "TZ": "UTC",
    }
    for key, value in case.env.items():
        if value is None:
            env.pop(key, None)
        else:
            env[key] = value
    return env


def run_case(case: Case, args: argparse.Namespace, base_tmp: Path, index: int) -> tuple[bool, list[str]]:
    timeout_ms = case.timeout_ms if case.timeout_ms is not None else args.timeout_ms
    safe_cat = "".join(ch if ch.isalnum() or ch in "-_." else "_" for ch in case.category)
    safe_name = "".join(ch if ch.isalnum() or ch in "-_." else "_" for ch in case.name)
    case_dir = base_tmp / f"{index:03d}-{safe_cat}-{safe_name}"
    home = case_dir / "home"
    home.mkdir(parents=True, exist_ok=True)
    stdin_path = case_dir / "stdin.bin"
    stdin_path.write_bytes(case.stdin)
    env = build_env(case, home)

    run_dirs: dict[str, Path] = {}
    for label in ("ours", "ref"):
        cwd = case_dir / label / "cwd"
        cwd.mkdir(parents=True, exist_ok=True)
        materialize_files(cwd, case.files)
        run_dirs[label] = cwd

    ours = execute(
        args.ours_path,
        case.args,
        run_dirs["ours"],
        env,
        stdin_path,
        case_dir / "ours" / "stdout.bin",
        case_dir / "ours" / "stderr.bin",
        timeout_ms,
    )
    ref = execute(
        args.ref_path,
        case.args,
        run_dirs["ref"],
        env,
        stdin_path,
        case_dir / "ref" / "stdout.bin",
        case_dir / "ref" / "stderr.bin",
        timeout_ms,
    )

    mismatches: list[str] = []
    if ours.launch_error or ref.launch_error:
        if ours.launch_error:
            mismatches.append(f"  ours launch failed: {ours.launch_error}")
        if ref.launch_error:
            mismatches.append(f"  ref launch failed: {ref.launch_error}")
    if ours.timed_out or ref.timed_out:
        if ours.timed_out:
            mismatches.append(f"  TIMEOUT ours after {timeout_ms} ms")
        if ref.timed_out:
            mismatches.append(f"  TIMEOUT ref after {timeout_ms} ms")
    if not ours.launch_error and not ref.launch_error and not ours.timed_out and not ref.timed_out:
        if ours.returncode != ref.returncode:
            mismatches.append(
                f"  exit status differs: ours={ours.status_text}, ref={ref.status_text}"
            )
    if not ours.launch_error and not ref.launch_error:
        if case.check_only:
            if bool(ours.stdout) != bool(ref.stdout):
                mismatches.append(
                    "  stdout emptiness differs (check-only): "
                    f"ours={len(ours.stdout)} bytes, ref={len(ref.stdout)} bytes"
                )
        elif ours.stdout != ref.stdout:
            mismatches.append(render_byte_diff("stdout", ours.stdout, ref.stdout))
        if ours.stderr != ref.stderr:
            mismatches.append(render_byte_diff("stderr", ours.stderr, ref.stderr))
    ours_tree = snapshot_tree(run_dirs["ours"])
    ref_tree = snapshot_tree(run_dirs["ref"])
    if ours_tree != ref_tree:
        mismatches.append(render_tree_diff(ours_tree, ref_tree))

    if mismatches:
        header = (
            f"FAIL {case.test_id} "
            f"(ours exit={ours.status_text}, ref exit={ref.status_text})"
        )
        if case.check_only:
            header += " [check-only]"
        if case.description:
            header += f" - {case.description}"
        return False, [header, *mismatches]
    return True, []


def select_cases(cases: list[Case], pattern: str | None) -> list[Case]:
    if pattern is None:
        return cases
    return [case for case in cases if pattern in case.test_id]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="scripts/diff-cli.sh",
        description="Differential CLI test harness comparing ./jq against reference jq 1.8.2.",
    )
    parser.add_argument(
        "--ours",
        default=str(REPO_ROOT / "jq"),
        metavar="PATH",
        help="candidate jq binary (default: <repo>/jq)",
    )
    parser.add_argument(
        "--ref",
        default=str(REPO_ROOT / ".ref" / "jq-1.8.2"),
        metavar="PATH",
        help="reference jq binary (default: <repo>/.ref/jq-1.8.2)",
    )
    parser.add_argument(
        "--filter",
        metavar="SUBSTR",
        help="run only cases whose category/name contains SUBSTR",
    )
    parser.add_argument(
        "--verbose",
        action="store_true",
        help="print PASS/SKIP lines as well as failures",
    )
    parser.add_argument(
        "--keep",
        action="store_true",
        help="keep per-case temporary directories",
    )
    parser.add_argument(
        "--max-fail",
        type=int,
        default=0,
        metavar="N",
        help="stop after N failed cases (0 = unlimited)",
    )
    parser.add_argument(
        "--timeout-ms",
        type=int,
        default=DEFAULT_TIMEOUT_MS,
        metavar="MS",
        help=f"default per-run timeout in ms (default: {DEFAULT_TIMEOUT_MS})",
    )
    ns = parser.parse_args(argv)
    if ns.max_fail < 0:
        parser.error("--max-fail must be >= 0")
    if ns.timeout_ms <= 0:
        parser.error("--timeout-ms must be positive")

    try:
        cases = load_cases()
        selected = select_cases(cases, ns.filter)
        if not selected:
            raise HarnessError(
                f"no cases matched --filter {ns.filter!r} (of {len(cases)} cases)"
            )
        ns.ours_path = resolve_binary(ns.ours, "ours")
        ns.ref_path = resolve_binary(ns.ref, "ref")
    except HarnessError as exc:
        print(f"diff-cli: error: {exc}", file=sys.stderr)
        return 2

    if ns.filter is not None:
        print(f"Selected {len(selected)} of {len(cases)} cases via --filter {ns.filter!r}")
    print(f"ours: {ns.ours_path}")
    print(f"ref:  {ns.ref_path}")

    base_tmp = Path(tempfile.mkdtemp(prefix="bj-diff-cli."))
    counts = {"pass": 0, "fail": 0, "skip": 0, "check_only_pass": 0, "not_run": 0}
    failed_ids: list[str] = []
    aborted = False
    started = time.monotonic()
    try:
        for index, case in enumerate(selected, 1):
            if case.skip_reason is not None:
                counts["skip"] += 1
                if ns.verbose:
                    print(f"SKIP {case.test_id} ({case.skip_reason})")
                continue
            ok, output_lines = run_case(case, ns, base_tmp, index)
            if ok:
                counts["pass"] += 1
                if case.check_only:
                    counts["check_only_pass"] += 1
                if ns.verbose:
                    suffix = " [check-only]" if case.check_only else ""
                    print(f"PASS {case.test_id}{suffix}")
            else:
                counts["fail"] += 1
                failed_ids.append(case.test_id)
                print("\n".join(output_lines))
                if ns.max_fail and counts["fail"] >= ns.max_fail:
                    remaining = selected[index:]
                    counts["not_run"] = len(remaining)
                    aborted = True
                    break
    except KeyboardInterrupt:
        elapsed = time.monotonic() - started
        print(
            f"\nInterrupted after {elapsed:.2f}s: "
            f"{counts['pass']} passed, {counts['fail']} failed, {counts['skip']} skipped",
            file=sys.stderr,
        )
        if ns.keep:
            print(f"Temp dirs kept under: {base_tmp}", file=sys.stderr)
        else:
            shutil.rmtree(base_tmp, ignore_errors=True)
        return 130
    finally:
        if ns.keep:
            pass
        elif base_tmp.exists():
            shutil.rmtree(base_tmp, ignore_errors=True)

    elapsed = time.monotonic() - started
    if ns.keep:
        print(f"Temp dirs kept under: {base_tmp}")
    print(
        f"Summary: {len(selected)} selected, {counts['pass']} passed, "
        f"{counts['fail']} failed, {counts['skip']} skipped"
        + (f", {counts['not_run']} not run" if aborted else "")
        + (f" (check-only passed: {counts['check_only_pass']})" if counts["check_only_pass"] else "")
        + f" in {elapsed:.2f}s"
    )
    if aborted:
        print(f"Aborted after --max-fail {ns.max_fail}")
    if failed_ids:
        print("Failed cases: " + ", ".join(failed_ids))
    return 1 if counts["fail"] else 0


if __name__ == "__main__":
    sys.exit(main())
