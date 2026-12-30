# bj — Plan

Reimplement jq 1.8.2 in Blood as a drop-in native `jq` CLI.

## Locked decisions

1. **Target:** jq 1.8.2 from <https://github.com/jqlang/jq>, tag `jq-1.8.2`
   (`34f7186b86743a083a589741b6cea95293524108`). Deliverable is a native
   binary named `jq`: CLI + jq language only. No `libjq` C ABI.
2. **Parity contract:** 100% behavioral parity with jq 1.8.2, verified by
   passing the complete upstream test suite unchanged:
   `tests/jqtest`, `tests/mantest`, `tests/shtest`, `tests/onigtest`,
   `tests/manonigtest`, `tests/base64test`, `tests/uritest`,
   `tests/optionaltest`, `tests/utf8test`, module tests, and `--run-tests`
   (including the built-in self-tests compiled into jq).
3. **FFI boundary:** C FFI is allowed **only** for vendored Oniguruma and
   decNumber, compiled statically into the binary via Blood's FFI build
   configuration. Everything else is Blood. No system library dependencies at
   runtime beyond the platform runtime/libc.
4. **Performance:** first-class goal — balanced startup, parse+serialize,
   filter compute, and memory. Exact jq behavior first; optimize after parity.
5. **Opt-in extension (after parity):** `--parallel[=N]` multi-core document
   processing with ordered output.

## Compatibility contract

- Match jq 1.8.2 language grammar, semantics, builtins, error messages and
  exits, JSON parsing/serialization edge cases (numbers via decNumber/literal
  preservation, UTF-8 validation/escaping, NaN/Infinity handling where jq
  accepts them), module search/loading (`-L`, `~/.jq`, `JQ_LIBRARY_PATH`,
  `import`/`include`/`modulemeta`), and CLI behavior.
- Match all jq 1.8.2 options, exit codes, and diagnostics, including:
  `-c`, `-C`/`-M`, `-S`, `-r`, `-R`, `-j`, `-a`, `-s`, `-n`, `-e`, `-f`,
  `--arg`/`--argjson`, `--slurpfile`/`--rawfile`, `--args`/`--jsonargs`,
  `--raw-output0`, `--seq`, `--stream`, `--stream-errors`, `--unbuffered`,
  `--indent`, `--tab`, `--sort-keys`, `--ascii-output`, `--join-output`,
  `--exit-status`, `--indent`, `--debug-dump-disasm`, `--debug-trace`,
  `--run-tests`, `-h`/`--help`, `-V`/`--version`, `--build-configuration`,
  `--`, environment variables (`JQ_COLORS`, `NO_COLOR`, locale/TZ behavior,
  `PAGER` for `env`), and exact stderr/stdout separation.
- Tests in `tests/upstream/` are untouched. The runner stages the tree so
  upstream runners see the directory layout they expect.
- Only after full parity may opt-in extensions be added; default jq behavior
  must remain unchanged.

## Milestones

### M0 — bootstrap (complete)

- Blood package `bj` (`package.blood`, `src/main.blood`) with working
  `blood check`, `blood test`, `blood build -o jq`; placeholder prints
  `jq-1.8.2` for `--version`/`-V`/no args and exits 2 for other invocations
  so upstream suites fail cleanly.
- Vendored deps under `vendor/`:
  - `vendor/oniguruma`: exact jq-1.8.2 submodule commit
    `4ef89209a239c1aea328cf13c05a2807e5c146d1`, with generated
    `src/config.h` and `src/bj_ffi.c` Blood ABI glue.
  - `vendor/decNumber`: verbatim copy of jq-1.8.2 `vendor/decNumber`.
  - Licenses retained (`vendor/oniguruma/COPYING`,
    `vendor/decNumber/ICU-license.html`, plus source notices).
- Blood FFI manifest compiles 49 Oniguruma sources + 2 decNumber sources
  statically; smoke tests in `src/ffi/onig_tests.blood` and
  `src/ffi/decnumber_tests.blood` prove regex compile/search and decimal
  parse/add/format.
- Upstream tests copied verbatim into `tests/upstream/` (42 files; C fuzz
  harnesses skipped). `scripts/run-upstream-tests.sh` runs all 9 shell
  runners with `JQ` pointing at the binary under test and reports per-suite
  pass/fail + logs under `target/upstream-logs/`.
- Reference jq 1.8.2 macOS arm64 binary at `.ref/jq-1.8.2`; jq-1.8.2 source
  checkout at `/tmp/jq-1.8.2`.

### M1 — JSON core

- Value representation and per-document arena (strings byte arena, arrays,
  insertion-ordered objects, numbers with f64 + raw literal + decNumber path).
- Iterative strict JSON parser with jq 1.8.2 acceptance and error positions
  (including invalid UTF-8 handling, big-number literal retention, truncation
  errors, `--seq` recovery, `--stream` events later in M3).
- Buffered serializer (compact/pretty/indent/tab/sort/ascii/color hooks) plus
  raw string output helpers.
- Differential tests vs `.ref/jq-1.8.2` for parse/serialize edge cases.

### M2 — jq front-end + VM/builtins

- Lexer/parser matching jq 1.8.2 grammar and diagnostics (precedence, string
  interpolation, `@format` strings, modules, `try`/`catch`, patterns,
  destructuring, `reduce`/`foreach`, function definitions, paths).
- AST and bytecode compiler + backtracking generator VM modeled on jq's
  execution model to guarantee semantics.
- Builtins split between Blood-native implementations and a jq-defined
  prelude ported from jq 1.8.2 `src/builtin.jq`; Oniguruma-backed regex
  builtins (`test`, `match`, `capture`, `scan`, `sub`, `gsub`, `split/1`,
  `splits`, `ltrimstr`? etc.) and decNumber-backed numeric operations.
- Differential testing of filters against `.ref/jq-1.8.2`.

### M3 — CLI parity + full upstream suite

- Full CLI module: option parsing, input modes/state, `--stream`, `--seq`,
  `-R`, `--slurp`, `--rawfile`, `--args`/`--jsonargs`, exit codes, exact
  error/warning formatting, color/env handling, module resolution, file
  handling, `--run-tests` mode including built-in self-tests.
- Complete upstream suite green unchanged (`scripts/run-upstream-tests.sh`
  with `JQ=./jq`, all 9 suites), plus module tests embedded in `shtest` and
  `jq.test`.
- Reference differential harness in CI/local scripts.

### M4 — performance

- Specialized/fused execution plans for common filters (path iteration,
  `.[]`, `map`, `select`, `length`, arithmetic) on top of the generic VM.
- SIMD JSON scanning/parsing, fast integer/f64 number paths, buffered I/O.
- Arena reuse/reset per top-level document, allocation reduction, object/array
  fast paths; benchmark harness vs `.ref/jq-1.8.2` reporting startup,
  parse+serialize, filter compute, and peak memory.

### M5 — opt-in extensions

- `--parallel[=N]` multi-core document processing with ordered output and
  jq-compatible semantics; default mode unchanged. Added only after parity.

## Upstream test harness (M0 baseline)

### Inventory (`tests/upstream/`, copied verbatim)

Top-level files (42 total including module/torture fixtures):

| Suite | Runner | Test data |
|---|---|---|
| `jq` | `jqtest` | `jq.test` (2635 lines) |
| `man` | `mantest` | `man.test` (994 lines) |
| `onig` | `onigtest` | `onig.test` (211 lines) |
| `manonig` | `manonigtest` | `manonig.test` (89 lines) |
| `base64` | `base64test` | `base64.test` (47 lines) |
| `uri` | `uritest` | `uri.test` (92 lines) |
| `optional` | `optionaltest` | `optional.test` (12 lines) |
| `utf8` | `utf8test` | shell driver, 24 lines |
| `shell` | `shtest` | shell script, 936 lines |

Supporting files: `setup` (shared by all runners), `jq-f-test.sh`
(invoked by `shtest` via PATH), `no-main-program.jq`,
`yes-main-program.jq`, `onig.supp`, `local.supp`,
`modules/` (18 fixture files: `a.jq`, `b/b.jq`, `c/c.jq`, `c/d.jq`,
cycle cases, `data.json`, `home1/.jq`, `home2/.jq/g.jq`,
`lib/jq/e/e.jq`, `lib/jq/f.jq`, `shadow1.jq`, `shadow2.jq`,
`syntaxerror/syntaxerror.jq`, `test_bind_order*.jq`), and
`torture/input0.json`.

Skipped from upstream copy: C fuzz harnesses `jq_fuzz_compile.c`,
`jq_fuzz_execute.cpp`, `jq_fuzz_fixed.cpp`, `jq_fuzz_load_file.c`,
`jq_fuzz_parse.c`, `jq_fuzz_parse_extended.c`,
`jq_fuzz_parse_stream.c`.

### How the runners work

- Every `.test` runner sources `setup`, which:
  - computes `JQTESTDIR` (runner's directory) and `JQBASEDIR` (`$JQTESTDIR/..`);
  - defaults `JQ=${JQ:-$JQBASEDIR/jq}`;
  - exports `LC_ALL=C`, optionally wraps commands with Valgrind when
    `ENABLE_VALGRIND` is set (off here);
  - sets `mods=$JQTESTDIR/modules`;
  - creates a temp dir `d` and cleans it on exit;
  - honors `TRACE_TESTS` (`set -x`).
- `jqtest`, `mantest`, `onigtest`, `manonigtest`, `base64test`, `uritest`,
  `optionaltest` run:
  `$JQ -L "$mods" --run-tests <test file>`.
  `mantest` additionally sets `PAGER=less`; `manonigtest` uses
  `$JQBASEDIR/tests/manonig.test`.
- `utf8test` loops over lengths, checks `-rn`, `-nef`, `-jn`, `-Rse`
  round-trips of multibyte UTF-8.
- `shtest` exercises CLI/streaming/module/error/color/env/halt/timezone/
  indentation/arg handling and invokes `tests/jq-f-test.sh` via PATH
  (`PATH=$JQBASEDIR:$PATH`) and tests `tests/modules` relative `-L` paths
  from `cd "$JQBASEDIR"`, plus `$HOME/.jq` module loading with
  `modules/home1`/`modules/home2`, `JQ_COLORS`, `NO_COLOR`, `TZ`, and
  `--debug-dump-disasm` constant folding.
- `--run-tests` file format (see `src/jq_test.c` in upstream):
  - comment/blank lines skipped (leading spaces/tabs allowed before `#`);
  - normal test: line 1 = jq program, line 2 = JSON input, following
    non-blank lines = expected JSON results (one per line) until blank/comment;
  - failing-program tests: `%%FAIL` or `%%FAIL IGNORE MSG` marker line, then
    program line, then optional expected error-message continuation lines until
    blank/comment (`%%FAIL` compares concatenated expected message prefix;
    `IGNORE MSG` checks compile failure only);
  - `--run-tests` accepts test files, `--skip N`, `--take N`;
  - each run also executes built-in state tests after file tests:
    `run_jq_start_state_tests`, `run_jq_compile_args_tests`,
    `run_jq_recompile_tests`, `run_jq_exhaust_and_reuse_tests`, and
    `run_jq_pthread_tests` (non-Windows);
  - output lines include `Test #N: '<program>' at line number L`,
    failure messages, and summary `P of T tests passed (B malformed, S skipped)`;
    exit 1 if any fail, exit 2 if `--skip` runs past EOF.

### Staging in `scripts/run-upstream-tests.sh`

Upstream runners assume the repo layout `$ROOT/tests/...` and a `jq`
executable at `$ROOT/jq` for `jq-f-test.sh`. Our tests live in
`tests/upstream/`. The script builds a temporary staging root with
`$stage/tests/<entry>` symlinks to every `tests/upstream/*` entry and
`$stage/jq` symlinked to the `JQ` binary, then runs each runner from
`$stage`. Per-suite logs go to `target/upstream-logs/<suite>.log`. With the
M0 stub, all 9 suites fail fast with exit 2 (expected). Pointing `JQ` at
`.ref/jq-1.8.2` yields 9/9 PASS, confirming the harness wiring.

## Verification gates

- M0: `blood check`, `blood test`, `blood build -o jq`, `./jq --version`,
  upstream runner reaches binary and fails cleanly with stub, reference
  binary reports `jq-1.8.2`, `/tmp/jq-1.8.2` exists at tag.
- M1–M2: differential tests vs `.ref/jq-1.8.2`; unit tests per module;
  no regressions in upstream runners as they come online.
- M3: all upstream suites exit 0 unchanged; `--run-tests` built-in tests
  pass.
- M4: benchmark harness with recorded before/after vs reference; no
  behavior changes.
- M5: opt-in flag tests; default paths unchanged; full upstream suite still
  green.
