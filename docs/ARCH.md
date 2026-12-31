# bj — Target Architecture (Blood)

Goal: a native Blood implementation of jq 1.8.2 with exact behavior and
competitive performance. No `libjq` C ABI. The only C is vendored Oniguruma
and decNumber, statically linked through Blood FFI.

## Parts

- [Target architecture and foundations](ARCH-target.md) — repository
  layout, values and memory, JSON parser/serializer, jq front-end, CLI, FFI
  boundary, testing strategy, non-goals, concrete value/JSON layers
  (M1a–M1b), and language front-end foundation (M2a1).
- [Parser, compiler, VM, and core builtins](ARCH-compiler-vm.md) — parser
  (M2a2), bytecode compiler (M2b1), VM and test runner (M2b2a), core
  builtins (M2b2b).

## Module linker (M2c1)

Implemented under `src/jq/` plus CLI/runner wiring:

- `src/jq/linker.blood` (`bj.jq.linker`): port of jq 1.8.2
  `linker.c` + `main.c` search-origin plumbing.
  - `LinkOptions { library_paths, jq_origin, prog_origin }` holds the raw
    `JQ_LIBRARY_PATH` list (strings) and optional origin attrs (None when
    unset, matching `jq_get_attr` invalid); `default_search_list()` returns
    `~/.jq`, `$ORIGIN/../lib/jq`, `$ORIGIN/../lib`;
    `origin_from_arg0()` implements `dirname(argv[0])`.
  - `validate_relpath` matches jq's exact NUL, backslash, `..` component and
    equal-consecutive-component errors (`jv_string_split` trailing-empty
    semantics included); `jq_realpath` mirrors `realpath(3)` (resolve only
    when the path exists, else return original), implemented with
    `std.sys.Fs.resolve` + `stat_follow_os`; `dirname`, `get_home`
    (HOME, then USERPROFILE, then HOMEDRIVE+HOMEPATH), `expand_home`.
  - `load_program(source, fname, opts)` / `load_program_str(...)` parse the
    top-level program into a shared arena/const pool/error collector, enforce
    `block_has_main` (`Top-level program not given (try ".")`), inject the
    optional `~/.jq` include (`optional:true`, `search:[home]`, `relpath:""`),
    then resolve dependencies iteratively (explicit frame stack, no Blood
    recursion): reverse import order, `search` metadata default `["."] +
    library_paths` or single/array string values only, candidate order
    `${spath}/${relpath}${suffix}`, `${spath}/${relpath}/jq/main${suffix}`,
    `${spath}/${relpath}/${basename}${suffix}` with `.jq`/`.json` suffixes,
    ENOENT-only candidate advance, non-ENOENT stat errors moving to the next
    search dir, search chain expansion for `~/`, `.`, `$ORIGIN/` and relative
    entries against `lib_origin` (`dirname(resolved)` for modules,
    `prog_origin` for main). Data imports produce `STORE_GLOBAL` const
    binders (raw sanitized string or all JSON values parsed into an array)
    bound as both `<as>` and `<as>::<as>`; code imports dedup by canonical
    resolved path with `loading` cycle detection (`circular import of
    <path>`), parse via library parse with module locfile id `2+i`, recurse
    deps with module dirname origin, `block_bind_self`, bind via
    `block_bind_library` (empty namespace for include), and append loaded
    library blocks in `lib_state` entry order before the program; final
    `block_drop_unreferenced(block_join(libs, program))`. Errors use jq's
    exact text/newlines (`module not found: ...`, `jq: error: ...\n`,
    `jq: error loading data file <path>: <reason>\n`, optional imports
    silently skipped except module syntax errors which still report).
  - `LinkedProgram { arena, consts, program, errors, main_locfile,
    module_locfiles }` exposes the linked IR and module locfiles (ids `2+i`).
  - `load_module_meta(h, relpath, search_list, jq_origin) -> ModuleMetaResult`:
    validates path, searches only the passed library dirs (no "."), reads
    raw/sanitized source, parses as library, clones module metadata into `h`
    (empty object when absent), appends `deps` (`block_take_imports`) and
    `defs` (`block_list_funcs(..., false)`), preserving key order; validation,
    missing-module and non-string errors match jq; unreadable/unparseable
    files yield null (see deviation below).
- `src/jq/compile.blood`: `report_at`/`expand_block`/`compile_tree` now take
  the full locfile list (indexed by IR locfile id, main 0, `<builtin>` 1,
  modules 2..) so unbound/break diagnostics inside module functions report
  the module file/line/column. Added `jq_compile_linked(linked, args)`
  (skips legacy re-prune/has-main because `load_program` already ran
  `block_drop_unreferenced`; runs `builtins_bind` after linking, bytecode
  compile and TCO optimize). Existing `jq_compile(ParseResult, args)` API is
  unchanged for module-free tests.
- `src/jq/native.blood`: `call` now declares `std.sys.Fs` and implements
  `modulemeta/0` (string input -> `load_module_meta` using
  `IoState.search_list` and optional `IoState.jq_origin`; non-string error
  `modulemeta input module name must be a string`; result value/error/null).
  `get_search_list`, `get_prog_origin`, `get_jq_origin` use the existing
  `IoState` fields. `src/jq/vm.blood`: `Vm.next` declares `std.sys.Fs` for
  native dispatch.
- `src/jq/testrunner.blood`: `run_tests_text` compiles through
  `load_program_str` + `jq_compile_linked` with `LinkOptions` carrying
  `opts.lib_dirs` as search paths and origins unset (matching `jq_test.c`);
  `IoState.search_list` gets the same dirs. Requires `std.sys.Fs` via
  `Vm.next`/modulemeta. `src/main.blood`: `-L` arguments are converted with
  `bj.jq.linker.jq_realpath` before entering `TestOptions.lib_dirs` (missing
  paths keep the original string like reference); no-`-L` run-tests has an
  empty search list like reference (defaults remain `default_search_list()`
  for normal CLI M3). `--version`/`--run-tests` scope unchanged.
- Tests: `src/jq/linker_tests.blood` (6 tests, MemFs/Env.Test/DecNumber,
  no host IO or reference binary): exact `validate_relpath` errors,
  `dirname`/defaults/`jq_realpath` (symlink + missing), module import/include
  binding order, shadowing, namespaced/data(raw+parsed) imports, relative
  `./`, `$ORIGIN`, `~/` home auto-include and `~/.jq` directory, third
  search candidate, missing/circular/syntax/library-main/bad-data/module
  locfile compile errors, modulemeta via the full runner, and direct
  `IoState` attr dispatch. Existing test files updated only to provide
  `std.sys.Fs.Empty` where native/vm/test runner now require Fs.
- Verification (final): `blood check` ok, `blood test` 172/172 passing
  (166 prior + 6 linker), `blood lint` 0 findings, `blood build -o jq` ok,
  `./jq --version` -> `jq-1.8.2`. Upstream: `jq.test` with `-L
  tests/upstream/modules` passes 536 of 551 (1 malformed) with all remaining
  15 failures date/time only (`strftime`/`strflocaltime`/`mktime`/`gmtime`/
  `strptime` lines 1845-1897 and 2550 + line-2552 input cascade);
  `base64.test` 10/10; `uri.test` 20/20; `man.test` 228/231 with
  `PAGER=less` (remaining 3 date/strptime; 226/231 without PAGER).
  Reference-derived probe files (modulemeta object/error parity, import
  binding/shadow/raw data, optional imports, cycles, bad JSON data, missing
  module/syntax/library-main errors, search list realpath/symlink/missing,
  candidate resolution) produced byte-identical stdout (and stderr except
  the known modulemeta parser-error stderr deviation and reference built-in
  self-test tail).
- Deviations/risks: (1) `modulemeta` on a module whose library parse fails
  returns `null` like jq but does not write the parser diagnostics to stderr
  because `native.call` has no stderr callback/service; (2) `--run-tests`
  leaves `PROGRAM_ORIGIN`/`JQ_ORIGIN` unset exactly like `jq_test.c`; normal
  CLI origin wiring (`origin_from_arg0`) awaits M3 CLI compilation since
  current main still only supports `--run-tests`/`--version`; (3) module/
  data files are read with a 1 GiB bounded regular-file reader (same limit
  as the runner) rather than unbounded `fread` chunks; (4) on the exotic
  case where an earlier dependency error exists before a later circular
  import aborts a context, our compile summary count is the collected
  message count rather than jq's return-1 override; standard cases match;
  (5) iterative linker uses `Fs.resolve`/`stat_follow_os` instead of C
  `realpath`/`stat`, verified equivalent for existing/missing/directory/
  symlink/candidate cases probed.

## Regex builtin (M2c2a)

Implemented jq 1.8.2's Oniguruma-backed `_match_impl/3` (`builtin.c` `f_match`
plus `f_match_name_iter`) and the `builtin.jq` regex builtins built on it
(`match`, `test`, `capture`, `scan`, `splits`, `split`, `sub`, `gsub`):

- `vendor/oniguruma/src/bj_ffi.c` glue additions:
  - `bj_onig_compile` now calls `onig_set_parse_depth_limit(1024)` before every
    `onig_new`, matching jq `main.c`'s stack-overflow guard
    (GHSA-f946-j5j2-4w5m) in tests and embedded contexts too.
  - Region accessors `bj_onig_num_captures`, `bj_onig_region_num_regs`,
    `bj_onig_region_beg`, `bj_onig_region_end` expose capture counts and
    byte-register offsets without raw pointer access in Blood.
  - `bj_onig_names_size` / `bj_onig_names_fill` encode `onig_foreach_name`
    results into a caller buffer as little-endian records
    (`u32 group`, `u32 name_len`, name bytes), one record per group when names
    are shared (duplicate `(?<a>..)(?<a>..)`), replacing C callbacks/global
    state with a two-pass buffer fill.
  - Added the six new symbols to `package.blood` `ffi.symbols`; `src/ffi/onig.blood`
    declares them on the `Onig` extern service (`empty_region` is now pub).
- `src/jq/regex.blood` (`bj.jq.regex`):
  - `match_impl(heap, input, regex, modifiers, testmode)` ports `f_match`
    exactly: type errors (`cannot be matched, as it is not a string`,
    `is not a string`), modifier parsing (`g/i/x/m/s/p/l/n`, always
    `CAPTURE_GROUP`, unknown char suffix ` is not a valid modifier string`),
    compile/search errors (`Regex failure: ...` via
    `onig_error_code_to_str`), testmode `testmode is .True` boolean result,
    global loop (`start = end[0]` or `end[0] + 1` on zero-width matches with
    `start <= byte_len` bound), byte-offset to codepoint conversion over
    UTF-8, zero-width match and empty/unmatched/named capture layouts
    (including jq's field insertion orders and zero-width capture offsets),
    and name propagation to captures/groups.
  - `compile_pattern` borrows the pattern bytes for the whole compile so
    `OnigErrorInfo.par` stays valid while formatting parameterized compile
    errors (e.g. `invalid group name <1>`, `undefined name <b> reference`);
    search errors use zeroed info (search error codes never need pattern
    parameters).
- `src/jq/native.blood`, `src/jq/vm.blood`, `src/jq/testrunner.blood`,
  `src/main.blood`: dispatch `NativeBuiltin.MatchImpl` to
  `bj.jq.regex.match_impl`, and propagate `needs { bj.ffi.onig.Onig }` from
  `native.call`/`Vm.next`/`run_tests_text`/`run_cli`; all test providers and
  `main` provide the `Onig` service.
- Tests: `src/ffi/onig_tests.blood` adds 3 glue tests (region offsets with
  duplicate named-group records, error parameter formatting, parse-depth
  rejection); new `src/jq/regex_tests.blood` adds 5 reference-derived test
  functions covering result shape/field order, named/duplicate/unmatched/empty
  captures, flags and testmode, zero-width global matches (including
  multibyte offsets), codepoint offsets, invalid types/modifiers/patterns
  (including deep nesting parse-depth error), and `sub`/`gsub`/`splits`/
  `split`/`scan`/`capture` integration. All expectations are embedded; tests
  do not invoke the reference binary.
- Verification (final): `blood check` ok, `blood lint` 0 findings,
  `blood test` 180/180 passing (172 prior + 3 onig glue + 5 regex),
  `blood build -o jq` ok, `./jq --version` -> `jq-1.8.2`,
  `otool -L jq` only `libSystem.B.dylib`.
  `./jq -L tests/upstream/modules --run-tests tests/upstream/onig.test`
  47/47; `manonig.test` 19/19; `jq.test` 536/551 (remaining 15 are
  date/time only); `base64.test` 10/10; `uri.test` 20/20; `man.test`
  228/231 with `PAGER=less` (remaining 3 date/strptime; 226/231 without).
  Ad-hoc reference parity probes (88 behavior cases and 16 error cases,
  including NUL/newline patterns, lookaround/empty captures, multibyte
  zero-width global offsets, and all modifier/type/compile errors) matched
  byte-for-byte.
- Deviations/risks: none known for regex behavior; regex compile errors that
  embed pattern text now preserve it via the borrowed pattern buffer.
  Search-error formatting uses a zeroed `OnigErrorInfo` because Oniguruma
  search error codes do not consume pattern parameters. The global loop reuses
  one Oniguruma `OnigRegion` across matches (jq frees/reallocs per non-zero
  match) with identical results. Date/time builtins, `modulemeta` stderr
  diagnostics, and full CLI remain deferred as before.

## Date/time builtins (M2c2b)

Implemented all jq 1.8.2 date/time builtins (`now`, `gmtime`, `localtime`,
`mktime`, `strftime`, `strflocaltime`, `strptime`) with exact port of
`builtin.c` (`f_now/f_gmtime/f_localtime/f_mktime/f_strftime/f_strflocaltime/
f_strptime`, `jv2tm`, `tm2jv`, `my_mktime`, `set_tm_wday`, `set_tm_yday`).
User-approved libc boundary: platform time/locale calls live in a tiny C shim;
all builtin semantics, field conversion, arrays and errors stay in Blood.

- `vendor/time/bj_time.c` (platform `struct tm` hidden; eight int32 fields in
  tm order = year-1900, mon, mday, hour, min, sec, wday, yday):
  - `bj_time_setlocale()` calls `setlocale(LC_ALL, "")` (jq `main.c` startup).
  - `bj_time_now()` uses `gettimeofday` (fallback `time(NULL)`), returning
    epoch seconds with microsecond fraction.
  - `bj_time_gmtime` / `bj_time_localtime` wrap `gmtime_r` / `localtime_r`,
    returning success or range failure without leaking `struct tm`.
  - `bj_time_mktime_utc` fills `struct tm`, runs jq's two-step UTC
    normalization/mktime (`timegm`, with a portable `TZ=UTC` mktime fallback
    for POSIX platforms lacking `timegm`), returns epoch seconds.
  - `bj_time_format_utc` runs jv2tm UTC normalization, saves `TZ`, sets
    `TZ=UTC` + `tzset()`, calls `strftime`, restores the original `TZ` (or
    unsets it) + `tzset()`, and returns the byte count (or -1). This matches
    jq's macOS timezone workaround for `%z`/`%Z`.
  - `bj_time_format_local` fills `struct tm` with `tm_isdst = -1`, runs
    `mktime` normalization, then local `strftime`.
  - `bj_time_strptime` wraps `strptime` with sentinel `tm_wday=8/tm_yday=367`,
    jq's exact failure rule (`*end != '\0' && !isspace(*end)`), macOS
    unconditional `set_tm_wday`/`set_tm_yday` recomputation (conditional
    sentinel path on other POSIX), and returns consumed byte offset or -1.
  - Only libc is linked (no new shared dependencies); the only heap allocation
    is the saved `TZ` string, freed on every success path.
- `package.blood`: adds `vendor/time/bj_time.c` and eight `ffi.symbols`
  entries (`bj_time_setlocale`, `bj_time_now`, `bj_time_gmtime`,
  `bj_time_localtime`, `bj_time_mktime_utc`, `bj_time_format_utc`,
  `bj_time_format_local`, `bj_time_strptime`); no raw libc symbols in Blood.
- `src/ffi/time.blood`: `extern service Time` with the eight thin wrappers;
  no `@repr(C)` structs needed (scalar/i64/f64 returns and caller slices).
- `src/jq/time.blood` (`bj.jq.time`):
  - `gmtime_val`/`localtime_val`: type errors (`gmtime() requires numeric
    inputs` / `localtime() requires numeric inputs`), `time_t` truncation with
    fractional `fsecs - floor(fsecs)` preserved in element 5 (including
    negative values and NaN -> NaN element dumping as `null`), range failure
    `error converting number of seconds since epoch to datetime`.
  - `mktime_val`: array/parsed input errors, missing trailing fields default
    0, non-number/NaN rejection, year subtracts 1900 before saturating
    f64->i32 conversion, UTC timegm result with jq's `-1` -> `invalid gmtime
    representation` and `-2` -> `mktime not supported on this platform` checks.
  - `strftime_val` (`local` flag selects strflocaltime): number input first
    runs gmtime/localtime, array input defers field parsing; format type is
    checked before array fields (matching jq's error order), NUL-truncated
    format bytes, `strlen(fmt)+100` buffer (no growth; overflow/timeout maps
    to `<name>/1: unknown system failure`), exact parsed/format errors.
    Number NaN reaches the parsed-datetime error after format check; infinite
    number yields gmtime/localtime conversion failure first.
  - `strptime_val`: string-input error, NUL-truncated input/format buffers,
    consumed-prefix offset, exact `date "<input>" does not match format
    "<fmt>"`, 8-element result plus 9th trailing-string element when
    non-whitespace is absent after a valid parse (trailing whitespace allowed
    and preserved), embedded NUL handling.
  - `now_val`: numeric epoch seconds.
- Wiring: `src/jq/native.blood` dispatches `.Strptime/.Strftime/.Strflocaltime/
  .Mktime/.Gmtime/.Localtime/.Now` to `bj.jq.time`; `needs { Time }`
  propagates through `native.call`/`Vm.next`/`run_tests_text`/`run_cli`.
  `src/main.blood` provides `Time` and calls `bj_time_setlocale()` before
  `run_cli` (so CLI and `--run-tests` honor `LC_ALL` like reference jq).
  Existing Blood tests updated only to provide `Time` where their helpers
  reach native dispatch; native_tests' old "strftime not implemented"
  expectation now checks the real parsed-input error.
- Tests: new `src/jq/time_tests.blood` (7 tests) with embedded
  reference-derived expectations covering now type/range, gmtime/localtime
  arrays, negative/fractional/NaN/huge/errors, mktime partial/normalized/
  special/errors, strftime UTC normalization/NUL/unknown/long/error-order/
  infinite/nan, strflocaltime errors and UTC purity within one process,
  strptime parsing/wday/yday/trailing whitespace+text/embedded NUL/errors,
  and fromdate/todate/iso8601 prelude wrappers. Tests never invoke reference.
- Verification (final): `blood check` ok, `blood lint` 0 findings, `blood
  test` 187/187 (180 prior + 7 time), `blood build -o jq` ok, `./jq --version`
  -> `jq-1.8.2`, `otool -L jq` only `libSystem.B.dylib`.
  `scripts/run-upstream-tests.sh jq man optional onig manonig base64 uri`
  7/7 suites pass: jq.test 550/550 (this checkout contains 550 tests; the
  reference binary also reports 550/550), man.test 231/231 with `PAGER=less`,
  optional.test 2/2, onig.test 47/47, manonig.test 19/19, base64.test 10/10,
  uri.test 20/20.
  Reference-derived differential probes: 97 core cases matched reference
  (96/97 pass on both binaries; the lone test #6 `nan | gmtime` is the jq
  test-runner's `null` JSON expected-value vs NaN runtime equality artifact,
  with identical `[1970,0,1,0,0,null,4,0]` dumps in both), 17 timezone cases
  passed 17/17 on both under `TZ=Asia/Tokyo`, `TZ=Europe/Paris` (winter and
  summer DST), `TZ=Etc/GMT+7`, and `TZ=America/New_York`, and 6 locale cases
  passed 6/6 on both under `LC_ALL=de_DE.UTF-8`, `fr_FR.UTF-8`, and
  `en_US.UTF-8`. Explicit shtest TZ probes (`TZ=Asia/Tokyo` JST,
  `TZ=Europe/Paris` CET/CEST, `TZ=Europe/Paris` UTC-only strftime,
  `TZ=Etc/GMT+7` strftime/strflocaltime purity) passed 1/1 each for both our
  binary and reference; `date` outputs matched. German/French month-name
  `strftime`/`strflocaltime` probes passed 2/2 each for both binaries and
  matched `date`.
- Deviations/risks: `bj_time_format_utc` temporarily mutates process-global
  `TZ` and calls `tzset` (then restores), so it is not thread-safe against
  concurrent timezone-sensitive calls — same global limitation as jq; document
  for future `--parallel`. gmtime/localtime error strings use the POSIX
  `*_r` branch (`gmtime() requires numeric inputs`, no extra parenless
  variant). `%j`/`%u` follow jq's macOS behavior (wday/yday always recomputed
  after strptime; no debug asserts in our shim, so mismatched `%j` input does
  not abort the process unlike an assert-enabled jq build). Non-macOS POSIX
  timegm fallback is implemented but not exercised on the macOS target.
  Test-runner NaN-vs-null equality quirk is inherited from jq value equality,
  not date formatting. Date/time builtins are now live; `modulemeta` stderr
  diagnostics and full CLI remain deferred as before.
