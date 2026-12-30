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

