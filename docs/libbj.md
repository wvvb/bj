# libbj

`libbj` is the native embedding library built from Blood. It compiles and
evaluates jq 1.8.2 filters without a CLI or stdio: callers supply filter,
input, and configuration bytes and receive stdout/stderr bytes and jq exit
codes through a custom native `bj_*` C ABI. It is **not** jq's `libjq` C ABI.

A safe Rust wrapper crate lives in `bindings/rust/`.

## Parts

- [API and behavior](libbj-api.md) — build and artifacts, handles/status/
  version, evaluation options and info, compiling, one-shot evaluation,
  streaming sessions, memory/lifetime/threading, and concurrency.

## C usage

Include the generated header and link against either artifact:

```sh
# static
cc -std=c11 -O2 -Iinclude app.c target/libbj/libbj.a -pthread -o app

# dynamic
cc -std=c11 -O2 -Iinclude app.c -Ltarget/libbj -lbj \
  -Wl,-rpath,$PWD/target/libbj -o app
```

On Linux, add `-lm` if needed. The header is C11 and C++11 compatible
(`extern "C"`, size/alignment `_Static_assert`/`static_assert`).

Example: initialize options, compile `map(.id)`, evaluate input, print output,
stderr, and the jq exit code, then free the program. The generated header is
authoritative for the exact C parameter and field types. For a valid call,
passing `(NULL, 0)` for output/error buffers is the size-query form: compile
reports the primary status with the full `err_len`, and eval reports
`BJ_ERR_BUFFER_TOO_SMALL` with `info.out_len`/`info.err_len` set.

```c
#include <stdint.h>
#include <stdio.h>
#include "libbj.h"

int main(void) {
    bj_eval_options opts;
    if (bj_eval_options_init(&opts) != BJ_OK) return 1;
    opts.flags |= BJ_EVAL_COMPACT;

    static const uint8_t filter[] = "map(.id)";
    static const uint8_t filename[] = "example.jq";
    static const uint8_t config[] = "{}";
    static const uint8_t input[] = "[{\"id\":1},{\"id\":2}]";
    uint8_t err[4096];
    uint64_t err_len = 0;
    bj_program_t program = 0;

    int32_t rc = bj_program_compile(
        filter, sizeof filter - 1,
        filename, sizeof filename - 1,
        config, sizeof config - 1,
        &program, err, sizeof err, &err_len);
    if (rc != BJ_OK) {
        size_t n = err_len < sizeof err ? (size_t)err_len : sizeof err;
        fwrite(err, 1, n, stderr);
        return 1;
    }

    uint8_t out[4096];
    uint8_t eval_err[4096];
    bj_eval_info info;

    rc = bj_program_eval(
        program, input, sizeof input - 1, &opts,
        out, sizeof out, eval_err, sizeof eval_err, &info);
    if (rc == BJ_ERR_BUFFER_TOO_SMALL) {
        fprintf(stderr, "need %llu stdout bytes and %llu stderr bytes\n",
                (unsigned long long)info.out_len,
                (unsigned long long)info.err_len);
        bj_program_free(program);
        return 1;
    }
    if (rc != BJ_OK) {
        fprintf(stderr, "eval failed: status %d\n", rc);
        bj_program_free(program);
        return 1;
    }

    size_t out_n = (size_t)(info.out_len < sizeof out ? info.out_len : sizeof out);
    size_t err_n = (size_t)(info.err_len < sizeof eval_err ? info.err_len : sizeof eval_err);
    fwrite(out, 1, out_n, stdout);
    fwrite(eval_err, 1, err_n, stderr);
    fprintf(stderr, "exit_code=%u\n", (unsigned)info.exit_code);

    bj_program_free(program);
    return 0;
}
```

For streaming input, create a session with `bj_session_new`, feed input chunks
with `bj_session_feed` (`eof` is `0` or `1`; pass `1` on the final chunk or a
final empty feed), and repeatedly call `bj_session_pull_out` and
`bj_session_pull_err`. `bj_session_pull_out` drives processing as needed;
`bj_session_pull_err` only drains stderr already produced. Stop when
`bj_session_done` is true and both pulls return `0`, then call
`bj_session_free`. Foreign pthreads can call the API without registration;
`blood_thread_enter()`/`blood_thread_leave()` are optional per-thread exit-hook
cleanup.

## Rust bindings

The Rust workspace is under `bindings/rust/` (no external crates):

- `libbj-sys` — raw C ABI declarations (`libbj_sys::ffi`), `#[repr(C)]`
  layout assertions for `BjEvalOptions`/`BjEvalInfo`, and status/flag
  constants. `build.rs` links the static archive.
- `libbj` — safe wrapper: `Program`, `CompileOptions`, `EvalOptions`,
  `EvalOutput`, `EvalInfo`, `Error`/`ErrorKind`, and `Session`.
  `Program::eval`/`eval_str` use a streaming session internally so evaluation
  runs once; `EvalOutput` exposes `stdout`, `stderr`, `exit_code`, `halted`,
  `had_runtime_error`, `had_parse_error`, and `had_output_error`, plus
  `stdout_lossy()`, `stderr_lossy()`, and `into_stdout()`. Runtime/parse
  errors are returned in `EvalOutput`; `Err` is reserved for API failures.
- `libbj/tests/` — integration tests linking the library, not the CLI or
  Blood toolchain.

Run `scripts/build-libbj.sh` first. `libbj-sys/build.rs` looks for the static
archive in `LIBBJ_LIB_DIR` when set, otherwise in `<repo_root>/target/libbj`,
and links it with `static:+whole-archive=bj` (plus `m` on Linux). `cargo check`
works before the archive exists; linking and `cargo test` need it.

Basic compile and eval:

```rust
fn main() -> Result<(), libbj::Error> {
    let program = libbj::Program::compile("map(.id)")?;
    let out = program.eval(
        b"[{\"id\":1},{\"id\":2}]",
        &libbj::EvalOptions::default().compact(),
    )?;
    assert_eq!(out.exit_code, 0);
    print!("{}", out.stdout_lossy());
    Ok(())
}
```

Compile options carry the same data as the C config JSON. `arg` and
`positional` JSON-encode string values; `arg_json` and `positional_json` embed
raw JSON text verbatim. `library_path`, `jq_origin`, `prog_origin`, and
`filename` mirror the C config fields; `config_json()` returns the serialized
config. Named arguments (such as `$x`) and positional values for
`$ARGS.positional` are passed with `Program::compile_with`:

```rust
let opts = libbj::CompileOptions::default()
    .arg_json("x", "42")
    .positional("first");
let program = libbj::Program::compile_with("[$x, $ARGS.positional[]]", &opts)?;
```

Sessions use `feed`, `feed_eof`, `finish`, `pull_out`/`pull_err`,
`read_out_chunk`, and `done`:

```rust
let program = libbj::Program::compile(".[]")?;
let mut session = program.session(&libbj::EvalOptions::default().compact())?;

session.feed(b"1\n2\n")?;
loop {
    let chunk = session.read_out_chunk(64 * 1024)?;
    if chunk.is_empty() { break; }
    print!("{}", String::from_utf8_lossy(&chunk));
}
session.finish()?;
while !session.done() {
    let chunk = session.read_out_chunk(64 * 1024)?;
    if chunk.is_empty() { break; }
    print!("{}", String::from_utf8_lossy(&chunk));
}
let info = session.info()?;
```

`feed(&[u8])` feeds data, `feed_eof(&[u8])` feeds data and EOF, and `finish()`
signals EOF with no data; feeding after EOF or after `done` returns
`ErrorKind::InvalidArgument`. `pull_out(&mut buf)` and `pull_err(&mut buf)` copy
pending bytes into a caller buffer and return the byte count; `0` means no
bytes are currently available, not completion unless `session.done()` is true.
`read_out_chunk(max)` is a convenience that allocates up to `max` bytes and
performs one `pull_out`; `pull_err` only drains pending stderr (processing is
driven by `feed`, `feed_eof`, `finish`, or `pull_out`). After `done`, drain
both streams with `pull_out`/`pull_err` until both return `0`. `Session::info()`
returns cumulative `EvalInfo`, `done()` reports completion, `exit_code()`
returns the current/final jq exit code, and `feed_all_and_drain(&[u8])` feeds
an input with EOF and returns `(stdout, stderr, EvalInfo)`. A null-input
session is already done after creation and rejects feeding. `Session<'a>`
borrows its `Program`.

`Program` is immutable and `Send + Sync`; `Session` is conservatively neither
`Send` nor `Sync`.

## Limitations and differences from the `jq` CLI

- Sessions stream with bounded buffers, but a single large result may be
  buffered before it can be pulled. `bj_session_pull_err` only drains pending
  stderr; `bj_session_feed` and `bj_session_pull_out` drive processing.
- Keep the program handle alive while a session is used. After the program is
  freed, all session calls return `BJ_ERR_INVALID_HANDLE` except
  `bj_session_free`, which still frees the session and returns `BJ_OK`.
- No `input`/`inputs`-style input callback in the worker-safe VM: `input`
  raises `"break"`, `inputs` yields empty, and all top-level input comes from
  one-shot eval or session feed bytes.
- No file paths as input; eval and sessions accept bytes only. Read file
  contents in the caller and feed them as bytes.
- `modulemeta` is unavailable at runtime in the worker VM (`call_core`);
  module imports/includes still work at compile time through
  `library_paths`.
- No tty color auto-detection; color is controlled only by
  `BJ_EVAL_COLOR`/`BJ_EVAL_NO_COLOR`, with `JQ_COLORS` read from the
  environment.
- No CLI flags, help/version output, or test-runner mode (`--run-tests`)
  exposed by the library; options are passed through `bj_eval_options` and
  compile config JSON.
- No `--parallel` option. Concurrency is achieved by sharing an immutable
  `Program` across threads and creating an independent eval or session per
  thread.
- `$ENV`/`env` and `JQ_COLORS` read the process environment.
- `debug`, `stderr`, and `halt_error` output is captured into the stderr byte
  stream rather than written directly to process stderr.
- `BJ_EVAL_STREAM`/`BJ_EVAL_STREAM_ERRORS` provide jq's streaming parser
  events; they do not provide file-based input.

## Verification

From the repository root, the libbj verification path uses:

```sh
scripts/build-libbj.sh

# C ABI tests: static and dynamic
cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
  bindings/c/libbj_test.c target/libbj/libbj.a -pthread \
  -o /tmp/libbj_test_static && /tmp/libbj_test_static
cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
  bindings/c/libbj_test.c -Ltarget/libbj -lbj \
  -Wl,-rpath,$PWD/target/libbj -o /tmp/libbj_test_dynamic && /tmp/libbj_test_dynamic
# libbj_thread_test.c uses the same two link forms
cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
  bindings/c/libbj_thread_test.c target/libbj/libbj.a -pthread \
  -o /tmp/libbj_thread_test_static && /tmp/libbj_thread_test_static
cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
  bindings/c/libbj_thread_test.c -Ltarget/libbj -lbj \
  -Wl,-rpath,$PWD/target/libbj -o /tmp/libbj_thread_test_dynamic && /tmp/libbj_thread_test_dynamic
# C++11 include/link smoke test (static; same dynamic flags as above)
c++ -std=c++11 -O2 -Wall -Wextra -Werror -Iinclude \
  bindings/c/libbj_cpp_test.cpp target/libbj/libbj.a -pthread \
  -o /tmp/libbj_cpp_test_static && /tmp/libbj_cpp_test_static

# Rust bindings
(cd bindings/rust && cargo check --workspace --all-targets && cargo test --workspace)

# Blood core checks and tests
blood check
blood lint src/libbj/*.blood
blood test src/libbj/core_tests.blood

# CLI/upstream checks
scripts/run-upstream-tests.sh
scripts/diff-cli.sh --ref .ref/jq-1.8.2
```

The C suite also includes `bindings/c/libbj_thread_test.c` (unregistered pthreads
and explicit `blood_thread_enter`/`leave`) and the C++11 include/link smoke
test `bindings/c/libbj_cpp_test.cpp`. `otool -L target/libbj/libbj.dylib`
verifies the shared library depends only on `libSystem.B.dylib`.

Observed results at the time of writing: C static/dynamic, C++11, and pthread
tests pass; Rust workspace tests pass; 15 libbj core tests pass; upstream jq
suites 9/9; CLI differential cases 199/199; 55-case libbj parity against
`.ref/jq-1.8.2` reported 0 mismatches.
