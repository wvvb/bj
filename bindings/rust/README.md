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
```

Then run the Rust tests from this directory:

```sh
cd bindings/rust
cargo test
```

`cargo check --workspace` works **before** `libbj.a` exists because `build.rs`
never fails on a missing archive; linking is only needed for `cargo test` /
`cargo build`.

### Library directory

`libbj-sys/build.rs` resolves the native library directory in this order:

1. `LIBBJ_LIB_DIR`, if set and non-empty.
2. `<repo_root>/target/libbj` (repo root is three levels above
   `bindings/rust/libbj-sys`).

It emits `cargo:rustc-link-search=native=<dir>` and
`cargo:rustc-link-lib=static:+whole-archive=bj` (and on Linux
