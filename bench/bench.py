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


def probe_ours(path: Path) -> tuple[bool, str]:
    """Return (ready, detail). Nonzero probe exit means CLI is not ready yet."""
    try:
        p = subprocess.run(
            [str(path), "-n", "1"],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=10,
        )
    except OSError as exc:
        raise BenchError(f"failed to run ours probe: {exc}") from exc
    if p.returncode != 0:
        return False, f"probe exit {p.returncode}"
    if p.stdout.strip() != b"1":
        raise BenchError(
            f"ours probe ./jq -n 1 exited 0 but printed {p.stdout!r} "
            f"(expected b'1\\n'); stderr={p.stderr.decode(errors='replace')!r}"
        )
    return True, "ok"


def parse_bsd_time_rss(stderr: str) -> Optional[int]:
    m = re.search(r"^\s*(\d+)\s+maximum resident set size\s*$", stderr, re.MULTILINE)
    return int(m.group(1)) if m else None


def parse_gnu_time_rss(stderr: str) -> Optional[int]:
    m = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", stderr)
    return int(m.group(1)) * 1024 if m else None


def _time_command(cmd: list[str]) -> tuple[list[str], bool]:
    time_bin = "/usr/bin/time"
    if not os.path.exists(time_bin):
        raise BenchError("--rss requested but /usr/bin/time is not available")
    if sys.platform == "darwin":
        return [time_bin, "-l", *cmd], True
    return [time_bin, "-v", *cmd], False


def run_timed(cmd: list[str], want_rss: bool) -> tuple[float, Optional[int]]:
    """Run cmd, return (wall_ms, peak_rss_bytes or None). Raises RunError."""
    stderr_text = ""
    if want_rss:
        wrapped, is_bsd = _time_command(cmd)
        t0 = time.perf_counter()
        p = subprocess.run(
            wrapped,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        ms = (time.perf_counter() - t0) * 1000.0
        stderr_text = p.stderr.decode(errors="replace")
        if p.returncode != 0:
            raise RunError(
                f"exit {p.returncode} (wrapped with /usr/bin/time): {stderr_text.strip()[:2000]}"
            )
        rss = parse_bsd_time_rss(stderr_text) if is_bsd else parse_gnu_time_rss(stderr_text)
        if rss is None:
            raise BenchError(
                "--rss: could not parse peak RSS from /usr/bin/time output:\n"
                f"{stderr_text[:1000]}"
            )
        return ms, rss

    t0 = time.perf_counter()
    p = subprocess.run(
        cmd,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
    )
    ms = (time.perf_counter() - t0) * 1000.0
    if p.returncode != 0:
        stderr_text = p.stderr.decode(errors="replace").strip()
        raise RunError(f"exit {p.returncode}: {stderr_text[:2000]}")
    return ms, None


def capture_output(cmd: list[str]) -> tuple[int, str, int, str]:
    """Run cmd, hash stdout incrementally, return (rc, sha256, bytes, stderr_excerpt)."""
    with tempfile.TemporaryFile() as errf:
        try:
            proc = subprocess.Popen(
                cmd,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=errf,
            )
        except OSError as exc:
            raise RunError(f"failed to start: {exc}") from exc
        assert proc.stdout is not None
        h = hashlib.sha256()
        nbytes = 0
        while True:
            chunk = proc.stdout.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
            nbytes += len(chunk)
        rc = proc.wait()
        errf.seek(0)
        err = errf.read(65536).decode(errors="replace").strip()
    return rc, h.hexdigest(), nbytes, err


def measure_workload(
    workload: Workload, binary: Path, startup_n: int, want_rss: bool
) -> tuple[float, Optional[int]]:
    if workload.is_startup:
        cmd = workload.real_args(binary)
        t0 = time.perf_counter()
        for i in range(startup_n):
            p = subprocess.run(
                cmd,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
            )
            if p.returncode != 0:
                err = p.stderr.decode(errors="replace").strip()
                raise RunError(
                    f"exit {p.returncode} on invocation {i + 1}/{startup_n}: {err[:2000]}"
                )
        total_ms = (time.perf_counter() - t0) * 1000.0
        rss = None
        if want_rss:
            _, rss = run_timed(cmd, True)
        return total_ms / startup_n, rss

    cmd = workload.real_args(binary)
    return run_timed(cmd, want_rss)


def host_info() -> dict:
    info: dict = {
        "platform": platform.platform(),
        "system": platform.system(),
        "release": platform.release(),
        "machine": platform.machine(),
        "python": platform.python_version(),
        "cpus": os.cpu_count(),
    }

    def sysctl(name: str) -> Optional[str]:
        try:
            out = subprocess.check_output(
                ["sysctl", "-n", name], stderr=subprocess.DEVNULL, text=True
            )
            return out.strip()
        except (OSError, subprocess.CalledProcessError):
            return None

    if platform.system() == "Darwin":
        try:
            info["macos_version"] = subprocess.check_output(
                ["sw_vers", "-productVersion"], stderr=subprocess.DEVNULL, text=True
            ).strip()
            info["macos_build"] = subprocess.check_output(
                ["sw_vers", "-buildVersion"], stderr=subprocess.DEVNULL, text=True
            ).strip()
        except (OSError, subprocess.CalledProcessError):
            pass
        brand = sysctl("machdep.cpu.brand_string")
        if brand:
            info["cpu_brand"] = brand
        mem = sysctl("hw.memsize")
        if mem and mem.isdigit():
            info["memory_bytes"] = int(mem)
    return info


def list_datasets() -> list[dict]:
    if not DATA_DIR.exists():
        return []
    out = []
    for p in sorted(DATA_DIR.iterdir()):
        if not p.is_file() or p.name.startswith("."):
            continue
        size = p.stat().st_size
        out.append({"name": p.name, "bytes": size, "mb": size / 1_000_000})
    return out


def stats_from_ms(samples: list[float]) -> dict:
    med = statistics.median(samples)
    mad = statistics.median([abs(x - med) for x in samples])
    stdev = statistics.stdev(samples) if len(samples) > 1 else 0.0
    return {
        "median_ms": med,
        "min_ms": min(samples),
        "max_ms": max(samples),
        "mad_ms": mad,
        "stdev_ms": stdev,
    }


def fmt_num(x: Optional[float], digits: int = 2) -> str:
    if x is None:
        return "-"
    return f"{x:.{digits}f}"


def render_markdown(report: dict) -> str:
    lines: list[str] = []
    lines.append("# Benchmark report")
    lines.append("")
    m = report["machine"]
    machine_bits = []
    if m.get("cpu_brand"):
        machine_bits.append(m["cpu_brand"])
    if m.get("macos_version"):
        machine_bits.append(f"macOS {m['macos_version']} ({m.get('macos_build', 'unknown')})")
    else:
        machine_bits.append(f"{m.get('system', 'unknown')} {m.get('release', '')}".strip())
    machine_bits.append(m.get("machine", "unknown"))
    if m.get("cpus"):
        machine_bits.append(f"{m['cpus']} CPUs")
    if m.get("memory_bytes"):
        machine_bits.append(f"{m['memory_bytes'] / (1024**3):.1f} GiB RAM")
    lines.append(f"- Machine: {', '.join(machine_bits)}")
    lines.append(f"- Python: {m.get('python')}")
    lines.append(f"- Generated: {report['generated_at']}")

    for eng_name in ("ref", "ours"):
        e = report["engines"].get(eng_name)
        if not e:
            continue
        status = e["status"]
        if status == "ready":
            status_s = f"`{e['version']}`"
        elif status == "not_ready":
            status_s = "CLI not ready (skip)"
        elif status == "not_selected":
            status_s = "not selected"
        else:
            status_s = status
        lines.append(f"- {eng_name}: `{e['path']}` — {status_s}")

    opts = report["options"]
    lines.append(
        f"- Runs/workload: {opts['runs']}; warmup: {opts['warmup']}; "
        f"RSS measured: {'yes (/usr/bin/time)' if opts['rss'] else 'no'}; "
        f"output check: {'yes' if opts['check'] else 'no'}; "
        f"startup iterations: {opts['startup_n']}"
    )
    lines.append("")

    if report["notes"]:
        lines.append("## Notes")
        for note in report["notes"]:
            lines.append(f"- {note}")
        lines.append("")

    datasets = report["datasets"]
    if datasets:
        lines.append("## Datasets")
        lines.append("")
        lines.append("| Dataset | Size (MB) | Bytes |")
        lines.append("|---|---:|---:|")
        for d in datasets:
            lines.append(f"| `{d['name']}` | {d['mb']:.2f} | {d['bytes']} |")
        lines.append("")

    lines.append("## Workloads")
    lines.append("")
    lines.append("| Workload | Category | Input | Command |")
    lines.append("|---|---|---|---|")
    for w in report["workloads"]:
        cmd = w["command"]
        lines.append(
            f"| `{w['name']}` | {w['category']} | `{w['input']}` | `{cmd}` |"
        )
    lines.append("")

    lines.append("## Results")
    lines.append("")
    results = report["results"]
    if not results:
        lines.append("_No engines were benchmarked._")
        lines.append("")
    else:
        lines.append(
            "| Engine | Workload | Category | Median ms | Min ms | MAD ms | MB/s | Peak RSS (MiB) |"
        )
        lines.append("|---|---|---|---:|---:|---:|---:|---:|")
        for r in results:
            rss = "-" if r["rss_bytes"] is None else f"{r['rss_bytes'] / (1024**2):.1f}"
            mbps = "-" if r["mb_per_s"] is None else f"{r['mb_per_s']:.1f}"
            lines.append(
                f"| {r['engine']} | `{r['workload']}` | {r['category']} | "
                f"{r['median_ms']:.2f} | {r['min_ms']:.2f} | {r['mad_ms']:.2f} | "
                f"{mbps} | {rss} |"
            )
        lines.append("")
        if any(r.get("iterations", 1) > 1 for r in results):
            lines.append(
                "- `startup_200`: values are per-invocation averages over "
                f"{opts['startup_n']} `jq -n 1` runs; RSS is sampled from one invocation."
            )
            lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Benchmark bj vs reference jq on deterministic datasets.",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    parser.add_argument("--runs", type=int, default=5, help="timed runs per workload")
    parser.add_argument(
        "--warmup",
        nargs="?",
        const=1,
        type=int,
        default=1,
        help="untimed warmup runs per workload (0 disables)",
    )
    parser.add_argument(
        "--engine",
        choices=("ref", "ours", "both"),
        default="both",
        help="engine(s) to benchmark",
    )
    parser.add_argument(
        "--filter",
        metavar="SUBSTR",
        default=None,
        help="only run workloads whose category or name contains SUBSTR (case-insensitive)",
    )
    parser.add_argument("--json", action="store_true", help="emit JSON instead of Markdown")
    parser.add_argument(
        "--rss",
        action="store_true",
        help="measure peak RSS via /usr/bin/time (-l on macOS, -v elsewhere)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="hash/compare stdout between ref and ours before timing",
    )
    parser.add_argument("--out", metavar="FILE", help="write report to FILE instead of stdout")
    parser.add_argument(
        "--startup-n",
        type=int,
        default=200,
        help="number of jq invocations per startup-latency sample",
    )
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    parser.add_argument("--ref", type=Path, default=DEFAULT_REF)
    parser.add_argument("--ours", type=Path, default=DEFAULT_OURS)
    args = parser.parse_args(argv)

    if args.runs < 1:
        raise BenchError("--runs must be >= 1")
    if args.warmup < 0:
        raise BenchError("--warmup must be >= 0")
    if args.startup_n < 1:
        raise BenchError("--startup-n must be >= 1")

    ref_path = args.ref.expanduser()
    ours_path = args.ours.expanduser()
    workloads = load_workloads(args.manifest)
    if args.filter:
        needle = args.filter.lower()
        selected = [
            w
            for w in workloads
            if needle in w.name.lower() or needle in w.category.lower()
        ]
        if not selected:
            raise BenchError(f"--filter {args.filter!r} matched no workloads")
        workloads = selected

    for w in workloads:
        if w.is_startup:
            continue
        if not w.data_path().is_file():
            raise BenchError(
                f"dataset missing for workload {w.name!r}: {w.data_path()}\n"
                "Run: python3 bench/gen_data.py"
            )

    requested = ["ref", "ours"] if args.engine == "both" else [args.engine]
    notes: list[str] = []
    engines_report: dict[str, dict] = {}
    active: list[str] = []
    engine_paths: dict[str, Path] = {}

    if "ref" in requested:
        require_executable(ref_path, "reference")
        version = run_version(ref_path)
        engines_report["ref"] = {
            "path": display_path(ref_path),
            "status": "ready",
            "version": version,
        }
        active.append("ref")
        engine_paths["ref"] = ref_path
    else:
        engines_report["ref"] = {
            "path": display_path(ref_path),
            "status": "not_selected",
            "version": None,
        }

    if "ours" in requested:
        require_executable(ours_path, "ours")
        ready, detail = probe_ours(ours_path)
        if ready:
            version = run_version(ours_path)
            engines_report["ours"] = {
                "path": display_path(ours_path),
                "status": "ready",
                "version": version,
            }
            active.append("ours")
            engine_paths["ours"] = ours_path
        else:
            msg = "ours: CLI not ready (skip)"
            print(msg, file=sys.stderr)
            notes.append(msg)
            engines_report["ours"] = {
                "path": display_path(ours_path),
                "status": "not_ready",
                "version": None,
                "detail": detail,
            }
    else:
        engines_report["ours"] = {
            "path": display_path(ours_path),
            "status": "not_selected",
            "version": None,
        }

    # Correctness check pass (not timed; stdout is piped and hashed).
    if args.check and active:
        check_engines = list(active)
        # If only ours was selected, still compare against ref when it exists.
        if "ref" not in active and "ours" in active:
            require_executable(ref_path, "reference")
            check_engines.insert(0, "ref")
            engine_paths["ref"] = ref_path

        for w in workloads:
            ref_res = None
            for eng in check_engines:
                path = engine_paths[eng]
                cmd = w.real_args(path)
                if w.is_startup:
                    # Check one invocation rather than 200.
                    cmd = cmd
                rc, digest, nbytes, err = capture_output(cmd)
                if rc != 0:
                    raise RunError(
                        f"--check: {eng} workload {w.name!r} ({w.display_command(display_path(path), args.startup_n)}) "
                        f"exited {rc}: {err}"
                    )
                if eng == "ref":
                    ref_res = (digest, nbytes)
                    if "ours" not in active:
                        continue
                else:
                    if ref_res is None:
                        raise BenchError("internal: missing reference check result")
                    if (digest, nbytes) != ref_res:
                        raise BenchError(
                            f"--check failed for {w.name!r}: outputs differ\n"
                            f"  ref : sha256={ref_res[0]} bytes={ref_res[1]}\n"
                            f"  ours: sha256={digest} bytes={nbytes}"
                        )
        notes.append("Output check passed (--check)")

    sample_ms: dict[tuple[str, str], list[float]] = {
        (eng, w.name): [] for eng in active for w in workloads
    }
    sample_rss: dict[tuple[str, str], list[int]] = {
        (eng, w.name): [] for eng in active for w in workloads
    }

    if active:
        for w in workloads:
            if args.warmup > 0:
                for idx, eng in enumerate(active):
                    for _ in range(args.warmup):
                        try:
                            measure_workload(
                                w, engine_paths[eng], args.startup_n, args.rss
                            )
                        except RunError as exc:
                            raise RunError(
                                f"warmup failed: engine={eng} workload={w.name} "
                                f"cmd={w.display_command(display_path(engine_paths[eng]), args.startup_n)}: {exc}"
                            ) from exc
            for run_i in range(args.runs):
                order = active if run_i % 2 == 0 else list(reversed(active))
                for eng in order:
                    try:
                        ms, rss = measure_workload(
                            w, engine_paths[eng], args.startup_n, args.rss
                        )
                    except RunError as exc:
                        raise RunError(
                            f"engine={eng} workload={w.name} "
                            f"cmd={w.display_command(display_path(engine_paths[eng]), args.startup_n)}: {exc}"
                        ) from exc
                    sample_ms[(eng, w.name)].append(ms)
                    if rss is not None:
                        sample_rss[(eng, w.name)].append(rss)

    results: list[dict] = []
    for eng in active:
        for w in workloads:
            samples = sample_ms[(eng, w.name)]
            st = stats_from_ms(samples)
            if w.is_startup:
                mb_per_s = None
                iterations = args.startup_n
            else:
                size_bytes = w.data_path().stat().st_size
                seconds = st["median_ms"] / 1000.0
                mb_per_s = (size_bytes / 1_000_000.0) / seconds if seconds > 0 else None
                iterations = 1
            rss_values = sample_rss[(eng, w.name)]
            rss_bytes = max(rss_values) if rss_values else None
            results.append(
                {
                    "engine": eng,
                    "workload": w.name,
                    "category": w.category,
                    "dataset": w.dataset,
                    "args": list(w.args),
                    "command": w.display_command(
                        display_path(engine_paths[eng]), args.startup_n
                    ),
                    "iterations": iterations,
                    "runs_ms": samples,
                    "median_ms": st["median_ms"],
                    "min_ms": st["min_ms"],
                    "max_ms": st["max_ms"],
                    "mad_ms": st["mad_ms"],
                    "stdev_ms": st["stdev_ms"],
                    "mb_per_s": mb_per_s,
                    "rss_bytes": rss_bytes,
                }
            )

    report = {
        "generated_at": _dt.datetime.now(_dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "machine": host_info(),
        "engines": engines_report,
        "options": {
            "runs": args.runs,
            "warmup": args.warmup,
            "engine": args.engine,
            "filter": args.filter,
            "rss": args.rss,
            "check": args.check,
            "startup_n": args.startup_n,
        },
        "notes": notes,
        "datasets": list_datasets(),
        "workloads": [
            {
                "name": w.name,
                "category": w.category,
                "dataset": w.dataset,
                "input": w.input_label(),
                "args": list(w.args),
                "command": w.display_command("jq", args.startup_n),
                "startup_n": args.startup_n if w.is_startup else None,
            }
            for w in workloads
        ],
        "results": results,
    }

    output = (
        json.dumps(report, indent=2) + "\n"
        if args.json
        else render_markdown(report)
    )
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(output, encoding="utf-8")
    else:
        sys.stdout.write(output)
    return 0


def cli() -> int:
    try:
        return main()
    except BenchError as exc:
        print(f"bench: error: {exc}", file=sys.stderr)
        return 2
    except RunError as exc:
        print(f"bench: engine run failed: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(cli())
