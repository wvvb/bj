#!/usr/bin/env python3
"""Benchmark runner for bj vs reference jq 1.8.2.

Reads bench/workloads.txt, runs each workload against one or both engines with
interleaved repetitions, and reports median/min/MAD wall time, throughput and
(optionally) peak RSS. Output is Markdown by default, or JSON with --json.
"""

from __future__ import annotations

import argparse
import datetime as _dt
import json
import sys
from pathlib import Path
from typing import Optional

from bench_core import (
    DEFAULT_MANIFEST,
    DEFAULT_OURS,
    DEFAULT_REF,
    BenchError,
    RunError,
    capture_output,
    display_path,
    host_info,
    list_datasets,
    load_workloads,
    measure_workload,
    probe_ours,
    render_markdown,
    require_executable,
    run_version,
    stats_from_ms,
)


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
