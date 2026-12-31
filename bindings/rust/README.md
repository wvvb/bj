# libbj Rust bindings

Safe Rust bindings (`libbj`) and raw C ABI declarations (`libbj-sys`) for the
Blood jq 1.8.2 engine. No external crates.

## Layout

- `libbj-sys/` — `#[repr(C)]` `BjEvalOptions` / `BjEvalInfo`, status and eval
  flag constants, compile-time layout assertions, and raw `extern "C"`
  declarations in `libbj_sys::ffi`. `build.rs` links the static archive.
- `libbj/` — safe wrapper: `Program`, `EvalOptions`, `CompileOptions`,
  `EvalOutput`, `EvalInfo`, `Error` / `ErrorKind`. `Program::eval` is
  implemented with a streaming session internally (evaluation runs once, no
  two-pass output retry).
- `libbj/tests/` — integration tests linking `libbj`; they only call the
  library, never the `jq` CLI or Blood toolchain.

## Build and test

From the repository root, build the native library first:

```sh
scripts/build-libbj.sh        # produces target/libbj/libbj.a + include/libbj.h
