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

