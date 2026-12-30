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

## jq language front-end

- **Lexer**: jq tokens, comments (including line continuation), string
  interpolation `\(...)` (nested parsing), `@format` strings, numeric/ident
  edge cases, CRLF handling, source locations for diagnostics.
- **Parser**: jq 1.8.2 grammar and precedence, including:
  - pipes/comma, `as` bindings, destructuring patterns, `//`, `?`, `try`/
    `catch`, `reduce`/`foreach`, `if`/`then`/`elif`/`else`/`end`;
  - definitions (`def`, nested defs, function parameters as filters),
    recursion, operators with arities;
  - object/array construction, slice/index/iterate suffixes, optional
    suffixes, string interpolation;
  - modules: `module`, `import`, `include`, metadata expressions, search path
    semantics (`-L`, `~/.jq`, `JQ_LIBRARY_PATH`), circular-import detection,
    NUL rejection, syntax error formatting (tested by `shtest`).
- **AST**: typed arena/owned tree with source spans sufficient to reproduce
  jq error message format and line/column carets.
- **Compiler**: bytecode compiler modeled on jq's `compile.c` semantics:
  - filter values/backtracking, generator instructions, closures/environments,
    path expressions and `path()`/`paths` semantics;
  - exact arity/parameter limits (max 4095 params/local defs tested in
    `shtest`), variable/function binding order, shadowing;
  - constant folding matching jq's behavior (tested via
    `--debug-dump-disasm` line counts in `shtest`);
  - module compilation/caching and error reporting.
- **VM / execution model**: backtracking generator VM modeled on jq's
  execution model (value stack + fork/backtrack stack + call frames) to
  preserve exact semantics of `empty`, `error`, `try`, `?`, generators,
  `reduce`/`foreach`, path tracking, halt/exit codes. Strictly typed Blood
  structures; explicit operand/backtrack stacks; no recursion in hot loops.
- **Builtins**:
  - Blood-native: JSON/type/math/string/array/object operations, I/O/input
    builtins (`input`, `inputs`, `debug`, `stderr`, `halt`, `halt_error`),
    date/time (`strftime`, `strptime`, `mktime`, `gmtime`, `localtime`,
    `now`, TZ/locale behavior), encoding (`base64`, `@base64d`, `@uri`,
    `@csv`, `@tsv`, `@html`, `@sh`, `@json`, `@text`, `@base32`,
    `@base32d`), Oniguruma regex builtins, decNumber numeric builtins,
    streaming/fromstream/tostream helpers.
  - jq-defined prelude: port jq 1.8.2 `src/builtin.jq` into Blood-embedded
    jq source compiled through the same front-end, preserving exact error
    text and behavior (avoid hand-diverging from upstream).
  - Keep a clear registry mapping jq builtin names/arities to native IDs or
    prelude definitions.
- **Fast paths (M4)**: fused plans for common filter shapes (e.g.
  `.[]`, `.["k"]`, `map(...)`, `select(...)`, `length`, arithmetic chains)
  with guarded fallback to the generic VM; never change observable behavior.

## CLI module

M3 implements jq 1.8.2's CLI surface in Blood (`src/cli.blood` +
`src/main.blood`):

