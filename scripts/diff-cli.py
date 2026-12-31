#!/usr/bin/env python3
"""Differential CLI test harness for the Blood jq rewrite.

Each case is run twice against the same isolated fixtures: once with the
candidate binary and once with the reference jq. stdout, stderr, exit status,
and the final cwd file tree are compared. Case inputs are defined in
tests/cli/cases/*.jsonl; no expected outputs are stored.
"""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

from diff_cli_cases import (
    DEFAULT_TIMEOUT_MS,
    REPO_ROOT,
    HarnessError,
    load_cases,
    resolve_binary,
)
from diff_cli_runner import run_case, select_cases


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
