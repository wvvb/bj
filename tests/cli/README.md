# Differential CLI harness

`scripts/diff-cli.sh` runs a corpus of jq CLI invocations twice in isolated
working directories, once with the candidate binary and once with the jq 1.8.2
reference binary. It compares:

- stdout bytes
- stderr bytes
- exact process exit status (signal exits are compared too and displayed as
  `signal N`)
- the final cwd tree: relative paths, types, file bytes, modes, and symlink
  targets

Expectations are never stored: every case is judged against the reference
binary at run time. The harness complements `tests/upstream/shtest`; its
purpose is byte-level differential verification of the CLI surface.

## Running

```sh
scripts/diff-cli.sh                              # ./jq vs .ref/jq-1.8.2
scripts/diff-cli.sh --ref .ref/jq-1.8.2 \
                    --ours .ref/jq-1.8.2        # self-compare validation
scripts/diff-cli.sh --ours ./jq --ref .ref/jq-1.8.2 \
                    --filter flags/ --verbose
scripts/diff-cli.sh --max-fail 5 --keep          # stop early, keep temp dirs
```

Usage:

```
scripts/diff-cli.sh [--ours PATH] [--ref PATH] [--filter SUBSTR]
                    [--verbose] [--keep] [--max-fail N] [--timeout-ms MS]
```

- `--ours PATH`: candidate binary; default `<repo>/jq`.
- `--ref PATH`: reference binary; default `<repo>/.ref/jq-1.8.2`.
  Defaults are resolved relative to the script location, which is the same as
  `$PWD/jq` and `$PWD/.ref/jq-1.8.2` when run from the repo root. Explicit
  relative paths are resolved against the invocation cwd.
- `--filter SUBSTR`: run only cases whose `category/name` contains `SUBSTR`
  (case-sensitive substring match). An empty selection is an error (exit 2).
- `--verbose`: also print `PASS`/`SKIP` lines.
- `--keep`: keep the per-case temp directories and print their base path.
- `--max-fail N`: stop after `N` failed cases (`0`, the default, is unlimited).
  Remaining selected cases are reported as `not run`.
- `--timeout-ms MS`: default per-run timeout when a case does not specify
  `timeout_ms` (default `10000` ms). A per-case `timeout_ms` overrides it.
- Exit status: `0` if no case failed, `1` if any failed or timed out, `2` for
  usage/setup errors (including a missing binary or missing case directory),
  `130` on interrupt.

The shell entry point requires `bash` and `python3` (or set `PYTHON=...` to
choose the interpreter); the Python runner is `scripts/diff-cli.py`. If
`--ours` or `--ref` is missing or not executable, the harness prints a notice
and exits `2` without running cases.

### Output and failure diagnostics

For each failure the harness prints the case id, both exit statuses, and one
section per mismatch:

- stdout / stderr: byte lengths, first differing byte offset, line, column,
  then a bounded diff. Text diffs are unified line diffs capped at 18 lines
  and 220 escaped characters per line. Binary (NUL or non-UTF-8) diffs show
  bounded 64-byte hex/ASCII windows around the first difference.
- file tree: extra/missing files, changed file bytes (same bounded diff
  format), mode changes, type changes, and symlink target changes.
- timeouts print `TIMEOUT ours/ref after N ms` and count as failures even if
  both sides time out. Processes are killed as a process group.

