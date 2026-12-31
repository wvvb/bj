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
`cargo:rustc-link-lib=m`). The `+whole-archive` modifier forces the static
archive even when `libbj.dylib`/`libbj.so` is present in the same directory,
so every Rust binary (including symbol-less unit-test binaries) stays static
instead of acquiring an `@rpath` load dependency. It tracks `LIBBJ_LIB_DIR`
and `<dir>/libbj.a` for rebuilds.

```sh
LIBBJ_LIB_DIR=/path/to/libdir cargo test
```

### Static vs. dynamic linking

- **Static (default):** the Rust crates link `libbj.a` from the directory
  above. For a C/C++ consumer of the generated `include/libbj.h`:

  ```sh
  cc app.c -Iinclude -Ltarget/libbj -lbj -lm -lpthread -o app
  ```

  Add platform-specific libraries if the archive requires them.
- **Dynamic:** if a shared `libbj.so` / `libbj.dylib` is available in the
  directory, C/C++ consumers can link against it instead:

  ```sh
  cc app.c -Iinclude -L<dir> -lbj -Wl,-rpath,<dir> -o app
  ```

  The Rust wrapper's default `build.rs` emits `static:+whole-archive=bj`; to
  use a dynamic library for a Rust build, adapt `libbj-sys/build.rs`
  (`dylib=bj` instead of `static:+whole-archive=bj`) and provide the
  library/rpath for the target platform.

## Usage

```rust
use libbj::{CompileOptions, EvalOptions, Program};

fn main() -> Result<(), libbj::Error> {
    let program = Program::compile("map(.id)")?;
    let out = program.eval(
        br#"[{"id":1},{"id":2}]"#,
        &EvalOptions::default().compact(),
    )?;
    assert_eq!(out.exit_code, 0);
    assert_eq!(out.stdout, b"[1,2]\n");
    Ok(())
}
```

Compile options carry named/positional arguments, module paths and origins:

```rust
use libbj::{CompileOptions, EvalOptions, Program};

let program = Program::compile_with(
    "[$name, $ARGS.positional[0]]",
    &CompileOptions::default()
        .arg("name", "world")
        .positional("first"),
)?;
let out = program.eval(b"null", &EvalOptions::default().compact())?;
assert_eq!(out.stdout_lossy(), "[\"world\",\"first\"]\n");
```

Streaming sessions borrow the program and let you feed input incrementally and
pull output/error chunks:

```rust
use libbj::{EvalOptions, Program};

let program = Program::compile(".")?;
let opts = EvalOptions::default().compact();
let mut session = program.session(&opts)?;
session.feed(b"{\"a\":1}\n")?;
// pull_out / read_out_chunk yields the first document before EOF.
session.finish()?;
// drain pull_out in a loop until done() is true, then until pull_out/pull_err return 0.
```

## API notes and preconditions

- `Program` handles are immutable, `Send + Sync`, and safe to share/evaluate
  concurrently from multiple threads. Drop frees the handle.
- `Session` borrows `&Program`, is conservatively `!Send + !Sync`, and must be
  used from one thread at a time. Drop frees the session.
- `Program::eval` / `eval_str` use a session internally: when `null_input` is
  set, input is ignored and not fed to the already-done session; otherwise the
  whole input is fed with EOF. Runtime/parse errors are returned in
  `EvalOutput` (`exit_code`, `had_*`, `stderr`), not as `Err`; `Err` is for API
  failures.
- `Session::feed`/`feed_eof` do not clone input. Do not feed after EOF or after
  the session is done (`ErrorKind::InvalidArgument`). For `null_input`, the
  session is done immediately after creation and feeding returns
  `InvalidArgument`.
- `pull_out`/`pull_err` return 0 when no bytes are currently available; negative
  C results are mapped to `Error`. `read_out_chunk(max)` allocates a `max`-byte
  buffer and pulls one chunk (empty when none available; `max == 0` returns
  empty without calling in).
- `EvalOptions` defaults to pretty output with indent 2 and no flags. Builder
  methods set flags: `compact`, `tab`, `indent(u8)` (clamped to 0..=7) or
  `with_indent(i32)` (clamped to `0..=7`), `sort_keys`, `ascii`, `raw`, `join`,
  `raw_output0`, `slurp`, `raw_input`, `null_input`, `seq`, `stream`,
  `stream_errors`, `color`, `no_color`, `exit_status`. Precedence: `compact`
  wins over `tab`/indent; `no_color` wins over `color`; colored output uses the
  process `JQ_COLORS` environment variable when color is enabled.
- `CompileOptions::arg`/`positional` JSON-encode their string values;
  `arg_json`/`positional_json` embed raw JSON text verbatim (invalid JSON is
  rejected by the library at compile time with `ErrorKind::InvalidArgument`).
  `filename` is passed separately from the config JSON. The default config is
  `{}`. `config_json()` exposes the serialized config.
- Compile errors carry the full jq stderr text in `Error::message` and
  `ErrorKind::Compile`. The initial error buffer is 8 KiB; if the library
  reports a longer error, `Program::compile_with` recompiles once with an
  exact-sized buffer to retrieve the full message (this means a failed compile
  whose diagnostic exceeds 8 KiB runs compilation twice).
- `Error` exposes `kind` / `message` (fields and accessors) plus `new` and
  `into_message`. `Error::Display` prints the message (jq error text for compile
  errors), or the error kind label if the message is empty. `ErrorKind` maps
  the C status codes plus `Abi` for unexpected statuses.

## C ABI limitations

- `input` / `inputs` builtins are not supported by the C ABI: `input` raises
  `"break"` and `inputs` yields empty.
- `modulemeta` is not supported.
- Sessions are single-threaded; the safe wrapper keeps `Session` `!Send` and
  `!Sync`.
- Color output depends on `JQ_COLORS` in the process environment.

## Environment for verification

After `scripts/build-libbj.sh` succeeds:

```sh
cd bindings/rust
cargo check --workspace
cargo test --workspace
# Optional alternate archive directory:
LIBBJ_LIB_DIR=/abs/path/to/dir cargo test --workspace
```
