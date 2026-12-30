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

`check_only: true` is for deterministic-exit cases with nondeterministic or
path-dependent output (for example `now`, or `get_search_list` with `-L` whose
result contains the temp cwd path). It still compares:

- exact exit status
- exact stderr bytes
- stdout emptiness parity (both empty or both non-empty; stdout bytes may
  differ)
- the final cwd file tree

It does not validate the shape or value of stdout. Cases that are byte-stable
should stay byte-compared; this is not a regex-normalization mechanism.

## Corpus

Current counts (199 cases, 2 `check_only`):

| category | cases | coverage |
| --- | ---: | --- |
| `basic` | 26 | identity/pretty/compact, scalar/array/object outputs, whitespace and multiple JSON docs, empty stdin, file args, multiple files, `-`, `--`, positional args/`$ARGS`, `--args`/`--jsonargs`, Unicode, numeric formatting (big literals, `-0`, exponents, NaN/Inf input) |
| `flags` | 76 | `-r`, `-j`, `--raw-output0` including NUL error exit 5, `-a`, `-S`, `-C`/`-M` ordering, `NO_COLOR`, `JQ_COLORS` custom/empty/invalid warning, `--tab`, `--indent 0..7/-1`, indent/tab/compact order, `--unbuffered`, `-s`, `-R`/`-Rs` (CRLF, blank lines, trailing newline, NUL, invalid UTF-8), `-n`/`input`/`inputs`, `-e` truthiness/no-output, `-b`, `--arg`/`--argjson`/`--rawfile`/`--slurpfile` (missing/bad/duplicate), `-f` (missing, NUL, empty, no-main, defs, arg) |
| `errors` | 28 | unknown short/long options, no args, malformed JSON (UTF-8/NUL/trailing comma/partial output), runtime errors (string/non-string/location), `halt`/`halt_error` statuses and stderr, compile errors, missing input files, file parse errors |
| `stream` | 24 | `--stream` nested/empty/scalars/multiple docs/errors, `--stream-errors` with `-s`, `--seq` valid/invalid/RS framing/parse-error recovery, `--seq` with stream, stream-errors, slurp, raw output |
| `integration` | 29 | regex test/match/gsub/invalid, dates with `TZ` overrides, `$ENV` set/unset/baseline, `input`/`inputs` stdin/multi-file/EOF, modules with `-L` (import/include/missing/missing dir), `get_search_list` (exact and check-only `-L`), `debug`, `--debug-dump-disasm` including constant folding |
| `meta` | 16 | `--version`, `-V`, `--help`, `-h`, `-hV`, `-Vh`, `--build-configuration`, custom `--run-tests` pass/fail/`%%FAIL`/`%%FAIL IGNORE MSG`/multiple files, `--skip`/`--take` quirks, missing `--skip` arg, run-tests disassembly, missing `-L` arg |

Fixtures under `tests/cli/fixtures/` are small reusable JSON, raw binary, filter,
module, and jq-test files. Binary/UTF-8 edge bytes are kept in fixture files or
inline base64; case stdin/files never require shell escaping.

### Adding a case

1. Put reusable inputs under `tests/cli/fixtures/` or inline them with
   `text`/`base64`.
2. Append one JSON object per line to the appropriate
   `tests/cli/cases/<category>.jsonl` (or add a new `<category>.jsonl`; the
   stem becomes the category).
3. Run the case against the reference twice and against the candidate:

```sh
scripts/diff-cli.sh --ours .ref/jq-1.8.2 --ref .ref/jq-1.8.2 --filter <name> --verbose
scripts/diff-cli.sh --filter <name> --verbose
```

Avoid outputs that expose the per-engine cwd or binary path (the two runs use
different cwd paths by design). If such a path is unavoidable, keep the case
deterministic in exit/stderr and mark `check_only`, or omit it. Plain
`get_search_list` is safe because it emits literal `$ORIGIN`/`~` entries, while
`get_search_list` with `-L mods` is marked `check_only`.

## Assumptions and limitations

- Requires the reference binary at `.ref/jq-1.8.2` (or `--ref`). If either
  binary is absent/non-executable, the harness reports an error and exits 2.
- `--build-configuration` is included intentionally and compares the exact
  reference build string; a candidate with different compile flags will fail
  that case until it matches (or the case is skipped for that build).
- Date tests depend on the host's `TZ` database for `America/New_York` and
  `Asia/Tokyo`; both binaries run on the same host with the same database.
  `LC_ALL=C` is the default locale.
- `--run-tests` runs that complete normally include the reference
  `jq_test.c` built-in self-test lines appended after the custom test file;
  candidate output must match the complete stream. `--run-tests` reads test
  input from stdin when no file arguments are given.
- Module-compile errors that include resolved absolute paths are deliberately
  not part of the exact corpus, because each engine runs in a separate temp
  cwd. Module success, missing-module errors, missing library dirs, and module
  search-list behavior are covered.
- The harness compares processes running on one host; signals, exact strings,
  and timezone/locale behavior are host-dependent in the same way jq is.
- Check-only cases still fail on exit/stderr/emptiness or file-tree mismatch;
  they only waive exact stdout content.
