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

