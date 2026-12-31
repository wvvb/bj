"""Case execution and diff reporting helpers for the diff-cli harness."""

from __future__ import annotations

import argparse
import difflib
import os
import signal
import stat
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from diff_cli_cases import Case, FileSpec, materialize_files

BASELINE_PATH = "/usr/bin:/bin:/usr/sbin:/sbin"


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
