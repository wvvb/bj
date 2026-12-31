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
| `BJ_ERR_INTERNAL` | 4 | Internal library failure |
| `BJ_ERR_BUFFER_TOO_SMALL` | 5 | Caller buffer too small; sizes are in `bj_eval_info` |
| `BJ_ERR_BUSY` | 6 | Session is already in use by another call/thread |

A Blood trap is a bug path, not normal error handling. If one occurs, exports
return `0` and the trap details are available from `blood_last_trap_code()`
and `blood_last_trap_msg()` (check on the calling thread immediately; `0`
means no trap).

## Evaluation options

`bj_eval_options` is 16 bytes. Call `bj_eval_options_init(&opts)` before use
(it returns `BJ_OK` and sets `struct_size = 16`, flags `0`, indent `2`, and
reserved `0`). Fields:

- `struct_size` — `16`.
- `flags` — bitmask below.
- `indent` — pretty-print spaces indent; default `2`, valid range `0..7`
  unless compact or tab output is selected.
- `reserved` — reserved; leave to `bj_eval_options_init`.

`bj_program_eval` and `bj_session_new` reject an options struct whose
`struct_size` is not `16`, that contains unknown flag bits, or whose `indent`
is outside `0..7` when neither `BJ_EVAL_COMPACT` nor `BJ_EVAL_TAB` is set.
They return `BJ_ERR_INVALID_ARGUMENT` and put `libbj: invalid options\n` in the
stderr bytes.

| Flag | Value | jq equivalent |
|---|---:|---|
| `BJ_EVAL_COMPACT` | 1 | `-c` |
| `BJ_EVAL_TAB` | 2 | `--tab` |
| `BJ_EVAL_SORT_KEYS` | 4 | `-S` |
| `BJ_EVAL_ASCII` | 8 | `-a` |
| `BJ_EVAL_RAW` | 16 | `-r` |
| `BJ_EVAL_JOIN` | 32 | `-j` |
| `BJ_EVAL_RAW0` | 64 | `--raw-output0` |
| `BJ_EVAL_SLURP` | 128 | `-s` |
| `BJ_EVAL_RAW_INPUT` | 256 | `-R` |
| `BJ_EVAL_NULL_INPUT` | 512 | `-n` |
| `BJ_EVAL_SEQ` | 1024 | `--seq` |
| `BJ_EVAL_COLOR` | 2048 | `-C` |
| `BJ_EVAL_NO_COLOR` | 4096 | `-M` |
| `BJ_EVAL_EXIT_STATUS` | 8192 | `-e` |
| `BJ_EVAL_STREAM` | 16384 | `--stream` |
| `BJ_EVAL_STREAM_ERRORS` | 32768 | `--stream-errors` (implies streaming) |

Flag precedence and details:

- `BJ_EVAL_COMPACT` wins over `BJ_EVAL_TAB`. Indent is used only for pretty
  space-indented output; compact or tab output ignores it.
- `BJ_EVAL_NO_COLOR` wins over `BJ_EVAL_COLOR`. There is no tty
  auto-detection: color is enabled only when `BJ_EVAL_COLOR` is set and
  `BJ_EVAL_NO_COLOR` is not.
- When color is enabled, `JQ_COLORS` is parsed from the process environment.
  An invalid value uses the default palette and emits
  `Failed to set $JQ_COLORS\n` to the stderr byte stream.
- `BJ_EVAL_JOIN` and `BJ_EVAL_RAW0` imply raw string output and suppress the
  newline after each result; `BJ_EVAL_RAW0` appends NUL and reports jq's
  output error (with `had_output_error`) if a raw string contains NUL.

### Eval info

`bj_eval_info` is 32 bytes. One-shot calls fill it completely; session calls
report cumulative counters.

| Field | Type | Meaning |
|---|---|---|
| `out_len` | `uint64_t` | Total stdout bytes required/produced |
| `err_len` | `uint64_t` | Total stderr bytes required/produced |
| `exit_code` | `int32_t` | jq CLI-style exit code (`0..255`) |
| `halted` | `uint8_t` | Non-zero if `halt`/`halt_error` halted execution |
| `had_runtime_error` | `uint8_t` | Non-zero if a runtime error was reported |
| `had_parse_error` | `uint8_t` | Non-zero if an input parse error was reported |
| `had_output_error` | `uint8_t` | Non-zero if output failed (for example NUL under `--raw-output0`) |
| `reserved` | `uint64_t` | Reserved; zeroed by the library |

## Compiling a program

```c
int32_t bj_program_compile(const uint8_t *filter_ptr, size_t filter_len,
                           const uint8_t *filename_ptr, size_t filename_len,
                           const uint8_t *config_ptr, size_t config_len,
                           uint64_t *out_program,
                           uint8_t *err_buf_ptr, size_t err_buf_len,
                           uint64_t *err_len);
```

- On success returns `BJ_OK` and writes a valid `bj_program_t` to
  `*out_program`.
- Compile errors return `BJ_ERR_COMPILE`, set `*out_program = 0`, and copy
  jq-formatted diagnostics (source carets and the final
  `jq: N compile error(s)` line) to the error buffer.
- `BJ_ERR_INVALID_ARGUMENT` is returned for invalid configuration JSON, a
  NUL byte in the filter (`jq: program file contains NUL bytes\n`), or a
  config schema error. Invalid UTF-8 in filter text is replaced with U+FFFD
  the way jq's loader does.
- Error text is copied up to `err_buf_len` bytes; `*err_len` receives the
  full required byte length even when truncated. Truncation does not change
  the primary status (for example, compile errors still return
  `BJ_ERR_COMPILE`). Retry compilation with a larger buffer when
  `*err_len > err_buf_len`.
- `filename` is the filter's locfile name; when absent or empty it defaults
  to `<top-level>`. `config` may be empty or `NULL` (length 0) for defaults.

### Compile config JSON

`config` is a JSON object. Empty input or `{}` uses all defaults; malformed
JSON, a non-object root, unknown keys, or wrong field types return
`BJ_ERR_INVALID_ARGUMENT` (diagnostic `libbj: invalid compile config: ...`).
Optional members:

| Key | Type | Default | Meaning |
|---|---|---|---|
| `args` | object | `{}` | Named `$name` bindings: name → JSON value. JSON strings remain jq strings (not re-parsed as JSON). |
| `positional` | array | `[]` | JSON values for `$ARGS.positional`. |
| `library_paths` | array of strings | `default_search_list()` | Module search paths (`-L`), resolved with `realpath` like the CLI. Non-empty replaces defaults; omitted or empty uses `bj.jq.linker.default_search_list()` (`~/.jq` and jq's standard `$ORIGIN/...` library paths). |
| `jq_origin` | string or `null` | `null` | jq origin attribute used for `$ORIGIN` expansion and origin builtins. |
| `prog_origin` | string or `null` | realpath of `.` | Program origin attribute used for relative module search and origin builtins. Omitting the key uses the default; an explicit `null` leaves it unset. |

CLI-compatible injection and environment:

- `$ARGS` (`{named, positional}`) and `$JQ_BUILD_CONFIGURATION` are injected
  like the jq CLI. A user-supplied named `ARGS` binding is overridden; a
  user-supplied `JQ_BUILD_CONFIGURATION` binding is respected.
- `$ENV` and `env` read the process environment.
- Module imports/includes are resolved through Blood's linker using
  `library_paths` and the origins above. Imported module locfiles use their
  resolved file names; the main filter's locfile defaults to `<top-level>`.

## One-shot evaluation

```c
int32_t bj_program_eval(uint64_t program,
                        const uint8_t *input_ptr, size_t input_len,
                        const bj_eval_options *opts,
                        uint8_t *out_buf_ptr, size_t out_buf_len,
                        uint8_t *err_buf_ptr, size_t err_buf_len,
                        bj_eval_info *info);
```

`opts` must be initialized with `bj_eval_options_init`. The program is
immutable and reusable across calls. One call consumes all input bytes exactly
once and copies stdout and stderr bytes into caller-owned buffers; no returned
buffer needs freeing.

- `info` is written before a normal return, including API-error and
  buffer-too-small returns. It records total required `out_len`/`err_len`,
  `exit_code`, and the error/halt flags. Sizes are total bytes, not just bytes
  copied; truncated output/error buffers still receive their prefix.
- API failures (`BJ_ERR_INVALID_ARGUMENT`, `BJ_ERR_INVALID_HANDLE`,
  `BJ_ERR_BUSY`, `BJ_ERR_INTERNAL`) take precedence over buffer sizing and
  return their own status, with a diagnostic in the error bytes where
  applicable.
- When the evaluation runs but either output buffer is smaller than
  `info.out_len`/`info.err_len`, the call returns `BJ_ERR_BUFFER_TOO_SMALL`.
  Callers may retry with buffers of at least those sizes; **evaluation
  re-runs**, so a retry repeats all work.
- Once buffers fit, runtime and input parse errors still return `BJ_OK`; they
  are reported through a nonzero `info.exit_code` (matching jq),
  `info.had_runtime_error`/`had_parse_error`, and stderr bytes. Compile
  errors happen only during `bj_program_compile`.

### Input modes

The library has no input files; all input arrives as bytes. Flags select jq's
CLI input semantics:

- Default — JSON value stream: multiple whitespace-separated/NDJSON documents.
- `BJ_EVAL_SLURP` — slurp parsed JSON values into one array (`[]` for empty
  input).
- `BJ_EVAL_RAW_INPUT` — raw lines following jq's `fgets` semantics: chunks up
  to the first newline or 4091 bytes, UTF-8 sanitization like jq, CR and NUL
  preserved, and trailing newline does not produce an extra empty line.
- `BJ_EVAL_RAW_INPUT | BJ_EVAL_SLURP` — all raw input as one string (empty
  input gives `""`).
- `BJ_EVAL_NULL_INPUT` — evaluate once with `null`; input bytes are ignored.
- `BJ_EVAL_SEQ` — jq's RS-framed `--seq` mode with parse-error recovery.
- `BJ_EVAL_STREAM` — emit jq's `--stream` parser events.
- `BJ_EVAL_STREAM_ERRORS` — implies `BJ_EVAL_STREAM` and reports parse errors
  as stream events.

### Output and diagnostics

Output bytes match the jq CLI for the selected flags: compact/pretty/indent/tab
formatting, sorted keys, ASCII-only escaping, raw/join/raw-output0 framing,
`--seq` (0x1E prefix before JSON result values), and colors. `debug`,
`stderr`, and `halt_error` write their bytes to the captured stderr stream,
not to process stderr.

Error and status behavior follows jq:

- Runtime errors use `jq: error (at <stdin>:LINE): ...` (the position is
  `<unknown>` when no input was read, including `-n`); `LINE` follows jq's
  input chunk/line tracking. Runtime errors on a document do not stop later
  documents, matching the CLI.
- Parse errors use `jq: parse error: ...` and stop the input stream.
- `--seq` recovery emits `jq: ignoring parse error: ...`.
- `BJ_EVAL_EXIT_STATUS` applies jq's `-e` exit-status rules; `info.exit_code`
  is always the jq CLI-style code (`0..255`), and `info.halted` reports
  `halt`/`halt_error`. `had_output_error` is set for output failures such as
  NUL under `--raw-output0`.

## Streaming sessions

Sessions evaluate incrementally with bounded internal buffers instead of
requiring all input and all output in memory at once. Each complete result is
buffered internally, so the largest single result may be buffered.

```c
int32_t bj_session_new(uint64_t program,
                       const bj_eval_options *opts,
                       uint64_t *out_session);
int32_t bj_session_feed(uint64_t session,
                        const uint8_t *data_ptr, size_t data_len,
                        uint8_t eof);
int64_t bj_session_pull_out(uint64_t session,
                            uint8_t *buf_ptr, size_t buf_len);
int64_t bj_session_pull_err(uint64_t session,
                            uint8_t *buf_ptr, size_t buf_len);
int32_t bj_session_info(uint64_t session, bj_eval_info *info);
int32_t bj_session_status(uint64_t session);
int32_t bj_session_exit_code(uint64_t session);
uint8_t bj_session_done(uint64_t session);
int32_t bj_session_free(uint64_t session);
```

Lifecycle and buffer rules:

- `bj_session_new` takes a program handle and initialized options and writes a
  session handle (zero on failure). Null-input sessions
  (`BJ_EVAL_NULL_INPUT`) evaluate once inside `bj_session_new` and are already
  done; feeding them returns `BJ_ERR_INVALID_ARGUMENT`. Pull their
  output/error bytes normally.
- Keep the program handle alive while the session is used. If the program is
  freed, every session operation except `bj_session_free` returns
  `BJ_ERR_INVALID_HANDLE` (pulls and `bj_session_exit_code` return the
  negative status, and `bj_session_done` returns `0`). `bj_session_free` still
  frees the session handle and returns `BJ_OK`.
- `bj_session_feed` appends input bytes (`eof` is `0` or `1`) and processes
  complete jq logical chunks/documents until more input is needed, the session
  is done, or a bounded output budget is reached. Chunking matches jq's line
  input: up to the first newline or 4091 bytes. A short value without a
  trailing newline is therefore completed by feeding a newline or by setting
  non-zero `eof` (an empty feed with `eof = 1` is allowed). Feeding after an
  EOF feed or after `done` returns `BJ_ERR_INVALID_ARGUMENT` and is a no-op.
- `bj_session_pull_out` drains pending stdout first, then drives processing
  while stdout is empty and the session is not done. It copies up to
  `buf_len` bytes and returns the number copied (`>= 0`), or a negative
  `-BJ_ERR_*` status. A return of `0` means no bytes are currently available —
  check `bj_session_done` to distinguish "needs more input" from completion.
  A zero-length pull returns `0` without driving processing.
- `bj_session_pull_err` only drains pending stderr; it never drives processing.
  `bj_session_feed` and `bj_session_pull_out` drive the VM. It returns bytes
  copied (`>= 0`) or a negative `-BJ_ERR_*` status; `0` means no pending
  stderr.
- `bj_session_info` reports cumulative `out_len`/`err_len` produced so far
  (even after pulls drain those bytes), error/halt flags, and `exit_code`
  (current before done, final after done).
- `bj_session_done` returns `1` after EOF has been consumed and evaluation
  has finished, and `0` otherwise (including invalid handles/busy sessions).
  Buffers may still contain bytes; keep pulling stdout and stderr until both
  return `0`.
- `bj_session_status` returns `BJ_OK` for a valid handle, including when the
  session is done or has reported jq errors, and `BJ_ERR_INVALID_HANDLE` /
  `BJ_ERR_BUSY` otherwise. Runtime/parse errors do not change this status;
  they appear in stderr, `info`, and `exit_code`.
- `bj_session_exit_code` returns the current jq exit code (`0..255`, final
  once done), or a negative `-BJ_ERR_*` for an API error.
- `bj_session_free` releases the session; double-free or invalid handles
  return `BJ_ERR_INVALID_HANDLE`.
- Multiple input documents are drained incrementally through the pull calls;
  a runtime error on one document does not stop later documents.

## Memory, lifetime, and threading

- All handles are caller-owned and released with `bj_program_free` /
  `bj_session_free`. Caller buffers remain caller-owned, borrowed for the
  duration of the call only, and never retained; no pointers into caller
  buffers escape the call.
- Invalid handles return errors instead of crashing. A handle must not be used
  after it has been freed.
- Byte slices are `(ptr, len)` pairs: `(NULL, 0)` is a valid empty slice, but a
  non-NULL pointer is required whenever `len` is nonzero (NULL with a nonzero
  length traps at entry). Struct-pointer arguments (`opts`, `info`) and
  scalar out-parameters must be non-NULL; NULL traps at entry.
- Writable scalar out-parameters (`out_program`, `out_session`, `err_len`)
  are written before a normal return even when the return status is nonzero;
  `bj_program_eval` also populates `info` before returning its status.
  Error/output buffers are truncated to their capacities and never overrun.
- Do not alias buffers passed to one call: overlapping slices where at least
  one buffer is mutable can trap at entry across the Blood ABI. Output and
  error buffers must not overlap each other or any readable input (read-only
  pointers may overlap).
- No stdio streams are used. Compilation and evaluation do not read stdin or
  write stdout/stderr; all filter/input/output/error bytes are passed through
  caller buffers. Module loading reads module files from `library_paths`.
- `$ENV`/`env` and `JQ_COLORS` are read from the process environment when an
  evaluation/session starts; there is no API to inject a custom environment.

### Concurrency

- Program handles are immutable. The handle is a process-local shared hot box
  holding an atomic reference-counted Blood `Shared<ProgramState>`; each call
  briefly claims the box, clones the shared reference, and runs under it.
  Concurrent `bj_program_eval` and `bj_session_new` calls are safe with
  private interpreter state per evaluation/session. A `bj_program_free`
  racing with a call that has already acquired its program reference is safe;
  do not use a handle ID after freeing it.
- Sessions are single-call objects stored in process-local shared hot boxes.
  Simultaneous calls on the same session may return `BJ_ERR_BUSY` (or
  `-BJ_ERR_BUSY` from pulls and `bj_session_exit_code`), and
  `bj_session_done` returns `0` while busy; a valid busy handle is not treated
  as invalid. A session can be moved to another thread with synchronization,
  but only one call may run at a time. In Rust, `Session` is conservatively
  `!Send` and `!Sync`; create one session per thread.
- Foreign (non-main) pthreads can call the API without explicit registration;
  the runtime adopts per-thread state on first use. `blood_thread_enter()` at
  thread start and `blood_thread_leave()` before thread exit are optional and
  register the per-thread exit hook (recommended when a long-lived process
  repeatedly creates and joins threads).
- In Rust, `Program` is `Send + Sync`; `Session` is neither `Send` nor `Sync`.
- The library has no global mutable interpreter state (process environment
  reads aside).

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
