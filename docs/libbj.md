# libbj

`libbj` is the native embedding library built from Blood. It compiles and
evaluates jq 1.8.2 filters without a CLI or stdio: callers supply filter,
input, and configuration bytes and receive stdout/stderr bytes and jq exit
codes through a custom native `bj_*` C ABI. It is **not** jq's `libjq` C ABI.

A safe Rust wrapper crate lives in `bindings/rust/`.

## Build and artifacts

`scripts/build-libbj.sh` builds the library from Blood and deterministically
regenerates the committed C header `include/libbj.h`. It runs the release
cdylib and staticlib builds:

```sh
blood build bj --release --emit cdylib \
  --emit-header target/libbj/libbj.generated.h \
  -o target/libbj/libbj.dylib
blood build bj --release --emit staticlib -o target/libbj/libbj.a
```

On Linux the shared library is `target/libbj/libbj.so`; the other artifact
names are unchanged. Outputs:

- `target/libbj/libbj.dylib` (`.so` on Linux) — shared library. On macOS
  `otool -L` lists only `libSystem.B.dylib`; Oniguruma and decNumber are
  built in.
- `target/libbj/libbj.a` — static archive with Oniguruma and decNumber
  objects included statically.
- `target/libbj/libbj.generated.h` — raw Blood `--emit-header` output, with
  namespace-prefixed struct names.
- `include/libbj.h` — committed public C header. The script normalizes the
  generated header's type names (`bj_libbj_bj_eval_options` →
  `bj_eval_options`, etc.) and prepends the public ABI preamble: status and
  flag constants, structs, and prototypes (no enums). Do not edit it by hand;
  `scripts/build-libbj.sh` regenerates it and copies it to
  `target/libbj/libbj.h`.
- `target/libbj/libbj.h` — copy of `include/libbj.h` for consumers linking
  from `target/libbj`.

The script also verifies that the shared library exports every public ABI
symbol. `package.blood`'s `ffi.symbols` admits the exported `bj_*` symbols.

## Handles, status, and version

Handles are opaque, process-local, non-zero `uint64_t` values
(`bj_program_t`, `bj_session_t`). `0` is invalid/stale. Handles are freed with
`bj_program_free` and `bj_session_free` (both return `int32_t`). Double-free or
an invalid handle returns `BJ_ERR_INVALID_HANDLE`; it never crashes or traps.

`uint32_t bj_abi_version(void)` returns `1`.

Status codes are `int32_t`:

| Constant | Value | Meaning |
|---|---:|---|
| `BJ_OK` | 0 | Success |
| `BJ_ERR_INVALID_ARGUMENT` | 1 | Invalid argument, configuration, or filter |
| `BJ_ERR_INVALID_HANDLE` | 2 | Invalid or stale handle |
| `BJ_ERR_COMPILE` | 3 | Filter compilation failed |
