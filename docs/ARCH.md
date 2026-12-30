# bj — Target Architecture (Blood)

Goal: a native Blood implementation of jq 1.8.2 with exact behavior and
competitive performance. No `libjq` C ABI. The only C is vendored Oniguruma
and decNumber, statically linked through Blood FFI.

## Repository layout (M0 → later)

- `package.blood` — package `bj`, entry `bj.main`, FFI manifest.
- `src/main.blood` — CLI entry point (M0 version flag stub; M3 full CLI).
- `src/ffi/onig.blood` — Oniguruma extern service, `@repr(C)` structs, glue
  calls, smoke tests in `src/ffi/onig_tests.blood`.
- `src/ffi/decnumber.blood` — decNumber extern service/struct bindings, smoke
  tests in `src/ffi/decnumber_tests.blood`.
- `vendor/oniguruma/` — pinned submodule source + `src/config.h` +
  `src/bj_ffi.c` wrapper glue.
- `vendor/decNumber/` — pinned decimal arithmetic source.
- `tests/upstream/` — verbatim jq 1.8.2 tests (read-only in spirit).
- `scripts/run-upstream-tests.sh` — staged upstream suite runner.
- `docs/PLAN.md`, `docs/ARCH.md` — plan and architecture.
- Later modules (suggested): `src/value.blood`, `src/arena.blood`,
  `src/json/parse.blood`, `src/json/print.blood`, `src/jq/lex.blood`,
  `src/jq/parse.blood`, `src/jq/ast.blood`, `src/jq/compile.blood`,
  `src/jq/vm.blood`, `src/builtins/*.blood`, `src/prelude.blood`,
  `src/cli.blood`, `src/modules.blood`, `src/run_tests.blood`.

## Values and memory

### Value model

- Values are **small `Copy` handles** into a **per-document arena**. A handle
  is a tagged index/offset (e.g. 64-bit: tag + arena offset/index) rather than
  a refcounted pointer. Copying a value is a register copy; no RC traffic.
- The arena owns:
  - **strings** in a contiguous byte arena (UTF-8 bytes; length + offset);
  - **arrays** as slices of value handles in a value arena;
  - **objects** as entries preserving **insertion order** (jq preserves key
    order and updates in place); later add a hash index for large objects
    while keeping insertion-order storage;
  - **number literals** (raw decimal text backing literal-preserving number
    semantics).
- The arena is reset per top-level input value. Long-lived state (CLI
  options, parsed program, module cache, prelude constants) lives outside the
  document arena. Nested/streaming modes may keep bounded sub-arenas; reset
  must be O(1) (`len = 0`) and buffers reused across documents.
- jq semantics require careful value identity/equality: structural equality
  for JSON values, numeric comparison via jq's number rules (literal vs
  double + decNumber exact comparison), object key ordering rules where
  applicable (`-S` only on output; equality is order-insensitive for objects).

### Numbers

jq 1.8.2 uses a dual representation:

- `f64` native number for fast arithmetic and most values;
- when a JSON literal cannot be represented exactly or literal preservation
  matters, store the **raw literal** plus a **decNumber** value computed with
  `decContext` (jq sets a large precision context; see upstream `src/jv.c`).
- Number semantics to mirror: canonical literal retention on parse/serialize
  (e.g. `1E123456789`), NaN/Infinity handling, `tostring`/`tojson` formatting,
  comparisons (`decNumberCompare` fallback), `floor`/`abs`/`tonumber`,
  integer/number distinction for indexing where jq checks values.

FFI path: `decNumber` structs (`digits`, `exponent`, `bits`, trailing
`lsu` units) must support arbitrary-length coefficients. The Blood binding
declares a header with trailing capacity; later general values will allocate
literal storage sized to the literal length (as upstream does with a trailing
`decNumber` + flexible units) and pass pointers into arenas.

### Error/result model

- Use Blood `fails { ... }` typed errors for internal layers and convert to
  jq's string/exit-code surface at the CLI boundary. Avoid panics/traps in
  production; allocation limits and stack/depth limits must be explicit
  (jq has limits tested by `shtest` and `--run-tests`).

## JSON parser and serializer

### Parser

- **Iterative** (explicit stack, no recursion) strict JSON parser producing
  arena values; supports jq 1.8.2 acceptance rules, error positions
  (`line`, `column`, byte offset), and recovery modes:
  - document stream parsing (multiple top-level values separated by
    whitespace, not commas, with exact errors);
  - `--seq` RS-delimited mode with parse-error ignoring/reporting;
  - raw-input modes (`-R`, `--rawfile`) and slurp (`-s`);
  - later `--stream` / `--stream-errors` event generation from the same parser
    (M3) with jq's path/scalar event format and error events.
- M1 parser is scalar-correct; M4 adds SIMD scanning (structural character
  classification, string scanning, whitespace/ASCII fast paths) behind the
  same event/API. Keep a single-pass incremental design that can be resumed
  across chunk boundaries for streaming and large inputs.
- Number token → fast `f64` parse; if the literal is not exactly round-trip
  representable (or has huge magnitude/precision), retain raw literal and
  create `decNumber` path. jq's exact literal selection rules are tested in
  `jq.test`/`man.test`; differential-test against `.ref/jq-1.8.2`.

### Serializer

- Writes directly into a buffered output (`std.sys.Stdio.write_out` or
  buffered writer) without building intermediate strings; supports:
  compact, pretty with `--indent N`/`--tab`, `--sort-keys`, `--ascii-output`,
  `--join-output`/`-j`, `--raw-output`/`-r`, `--raw-output0`,
  `--color-output`/`-C`, `--monochrome-output`/`-M`, terminal/color detection,
  `JQ_COLORS`/`NO_COLOR`.
- Exact jq escaping/number formatting (including `jvp_dtoa` behavior for
  doubles and literal preservation) is the compatibility target; M4 can add
  specialized fast paths for escaped string scanning and number caching.

