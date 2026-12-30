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

A final summary reports selected/passed/failed/skipped counts, not-run count
after `--max-fail`, check-only passes, elapsed time, and the failed case list.
`--keep` prints the temp base directory; each case directory contains
`stdin.bin`, `ours/cwd`, `ours/stdout.bin`, `ours/stderr.bin`, `ref/...`,
and `home/`.

## Case format

Cases live in `tests/cli/cases/<category>.jsonl`. Each non-empty line is one
JSON object; blank lines are ignored. The category name is the manifest file
stem (`basic`, `flags`, `errors`, `stream`, `integration`, `meta`). Case names
must be unique within the category, and unknown fields are rejected.

```json
{"name":"example","args":["-n","-c","--args","$ARGS","","line1\nline2","héllo 😀"]}
```

Fields:

| field | required | meaning |
| --- | --- | --- |
| `name` | yes | case name; case id is `<category>/<name>` |
| `args` | yes | array of argv strings after the binary path; exact bytes including `""`, newlines, Unicode, `-`, and `--` are preserved |
| `stdin` | no | stdin content; omitted means empty stdin |
| `files` | no | map of relative cwd paths to file content specs |
| `env` | no | map of env var names to string values, or `null` to remove a baseline variable |
| `timeout_ms` | no | per-run timeout in milliseconds; overrides `--timeout-ms` |
| `check_only` | no | boolean; see below (default `false`) |
| `skip` | no | `true` or a non-empty reason string; skips the case (`false`/absent runs it) |
| `description` | no | optional human note, included in failure headers |

Content specs (`stdin` and each `files` value) accept either a plain string
(shorthand for `{"text": ...}`) or an object with exactly one of:

- `{"text": "..."}`: UTF-8 text
- `{"base64": "..."}`: strict base64 bytes
- `{"fixture": "relative/path"}`: bytes from `tests/cli/fixtures/`

A file entry may also include `"mode": "0644"` (octal string; default `0644`).
Destination paths must be relative and must not contain `.` or `..` components.
Directories are created as needed. For example:

```json
{"name":"from-file-with-mode","args":["-c","-f","prog.jq","input.json"],
 "files":{
   "prog.jq":{"fixture":"filters/identity.jq","mode":"0640"},
   "input.json":{"text":"{\"a\":1}\n"}
 }}
```

### Environment baseline and isolation

Each case gets a fresh temp tree. The two engines run in separate cwds
(`ours/cwd` and `ref/cwd`) with identical fixture files, identical argv, and
identical stdin bytes. Both receive the same clean environment:

- `PATH=/usr/bin:/bin:/usr/sbin:/sbin`
- `HOME=<case temp>/home` (same path for both engines)
- `LC_ALL=C`
- `TZ=UTC`

All other host environment variables are omitted. `env` overrides values for
the case; `null` unsets a baseline or custom variable. `NO_COLOR`/`JQ_COLORS`
are absent unless a case sets them. Cases can override `TZ`, `LC_ALL`, etc.
The shared `home/` directory is not part of the cwd side-effect snapshot; jq
CLI filters do not write files, and the comparison covers the isolated cwd.

### `check_only`

