# bj — Target Architecture (Blood)

Goal: a native Blood implementation of jq 1.8.2 with exact behavior and
competitive performance. No `libjq` C ABI. The only C is vendored Oniguruma
and decNumber, statically linked through Blood FFI.

## Parts

- [Target architecture and foundations](ARCH-target.md) — repository
  layout, values and memory, JSON parser/serializer, jq front-end, CLI, FFI
  boundary, testing strategy, non-goals, concrete value/JSON layers
  (M1a–M1b), and language front-end foundation (M2a1).

## Parser (M2a2)

Implemented under `src/jq/`:

- `bind.blood` (`bj.jq.bind`): parser-time subset of `compile.c` binding
  (`block_bind_subblock_inner`, `block_bind_subblock`, `block_bind_each`,
  `block_bind`, `block_bind_referenced`, `block_bind_self`,
  `block_has_only_binders[_and_imports]`, `block_has_main`). The recursive C
  walk over `subfn`/`arglist` blocks is an explicit worklist; binding updates
  `bound_by`, `any_unbound`, `referenced`-free parse state and wildcard break
  distance exactly as jq. The linker/codegen helpers (`block_bind_library`,
  `block_drop_unreferenced`, `block_take_imports`, `block_list_funcs`) remain
  for M2b/M2c.
- `parse.blood` (`bj.jq.parse`): the complete jq 1.8.2 parser and
  parser.y/compile.c parser-time code generation. The LALR(1) driver embeds
  the Bison 3.8.2 tables from jq's generated `parser.c` (`yypact`/`yydefact`/
  `yypgoto`/`yydefgoto`/`yytable`/`yycheck`/`yyr1`/`yyr2`) and ports
  `yysyntax_error`, `yypcontext_expected_tokens` and the `yyerrlab`/
  `yyerrlab1` recovery flow, so syntax-error messages, expected-token lists,
  `error`-symbol locations and multi-error recovery match jq (including the
  multiline shtest 3-error sequence and the `. as []`/`. as {}` cases). Token
  and source locations follow Bison's `YYLLOC_DEFAULT`, including empty-rule
  locations; lexer errors are reported at token locations through
  `CompileErrors.report` and the token continues with a null literal like jq's
  `yylex` wrapper.
- Semantic actions cover all 168 grammar rules: precedence/associativity,
  `def`/parameters, `as` destructuring with `?//` alternation, `reduce`/
  `foreach` 2/3 forms, `if`/`elif`/`else`, `try`/`catch`, `label`/`break`,
  optional/index/slice suffixes, object shorthand/keyword keys,
  interpolation/`@format`, `$__loc__`, the `$$$$var` `LOADVN` hack, module/
  import/include metadata and library mode. Code-generation helpers match
  `parser.y` + `compile.c`: `gen_index`/`gen_index_opt`/`gen_slice_index`,
  constant folding via `bj.jq.ops.apply_binop` (`LOADK` or `ERRORK` with exact
  message), `gen_format`, `gen_definedor[_assign]`, `gen_update`, `gen_both`,
  `gen_cond`/`gen_condbranch`/`gen_and`/`gen_or`/`gen_try`/`gen_label`,
  `gen_collect` + const-array collapse, `gen_const_object` collapse (exact
  `PUSHK_UNDER`/`SUBEXP_BEGIN LOADK SUBEXP_END`/`INSERT` recognition),
  `gen_reduce`/`gen_foreach`, `gen_dictpair`, `gen_function` (regular params
  converted to `CLOSURE_PARAM` with `gen_var_binding`, reverse-formal binding,
  self-binding), `gen_module`/`gen_import`/`gen_import_meta` (object constants
  with jq's key order), `gen_loc_object`, `gen_destructure[_alt]`,
  `gen_array_matcher`/`gen_object_matcher`, `check_object_key`
  (`Cannot use <kind> (<dump>) as object key` with 30-byte truncation),
  `gen_location` and error-location failures. Driver/actions/binding are
  iterative (no Blood recursion on nesting or block depth).
- Public API (`bj.jq.parse`): `ParseResult { arena: IrArena, consts:
  ConstPool, program: Block, errors: CompileErrors, locfile: LocFile }` with
  `error_count()`, `is_ok()`, `messages()`, `summary()`. Entry points:
  `parse(source: [u8], fname: str)` / `parse_str(source: str, fname: str)`,
  `parse_library(...)` / `parse_library_str(...)` (jq_parse_library;
  a main expression reports jq's exact double-prefixed `jq: error: jq: error:
  library should only have function definitions, not a main expression`),
  `parse_with_locfile(move lf: LocFile, library: bool)` and
  `parse_into(arena, consts, errors, lf, library, locfile_id) -> Block` for
  reusing an arena/const pool/error collector (and recording a caller-chosen
  locfile id). On parse errors `program` is empty (`gen_noop`), matching
  `jq_parse`; error text is formatted via `CompileErrors.report`/`locfile`
  and the CLI summary is left to the caller.
- `parse_tests.blood` covers API/result helpers, `parse_into` reuse, binding
  assertions (filter params, `$` value params, self-recursion, cross-closure
  binding, shadowing, unreferenced-def dropping), IR fingerprints and
  constant-folding/object/array/string/slice/format shapes, import/include/
  module metadata constants and `$__loc__` line/name values, deep nesting
  (1000 nested parens and arrays), and 65 exact diagnostic probes from the
  reference binary (syntax/semantic/lexer errors, recovery locations and
  messages). `parse_corpus_tests.blood` is generated deterministically by
  `scripts/gen-parse-cases.sh` from `.ref/jq-1.8.2` and
  `tests/upstream/{jq,man,onig,manonig,base64,uri,optional}.test`: all 860
  normal programs parse with 0 errors; 19 `%%FAIL` cases are classified into
  16 parse-phase cases whose messages match the reference byte-for-byte and 3
  later-phase cases (`. as $foo | break $foo`,
  `. as $foo | [$foo, $bar]`, `import "syntaxerror" as e; .`) whose main
  parse succeeds with the expected later compile/binding/module-load errors
  recorded in the generated data for M2b/M2c; the 17 clean library modules
  under `tests/upstream/modules` parse via `parse_library` and the broken
  `syntaxerror/syntaxerror.jq` yields the exact upstream location error.
  Committed tests never invoke the reference binary.
- Deviations/notes: the dynamic parser stacks do not enforce Bison's
  `YYMAXDEPTH = 10000` `memory exhausted` cap (deeper nesting parses instead;
  1000-level nesting is covered); folded-away instructions remain as orphans
  in `IrArena` because the arena has no free list (block links/traversal match
  jq and M2b ignores unreachable instructions); parser constant slots are not
  deduplicated (jq likewise stores constants per instruction, while this
  arena keeps one `ConstPool` slot per created constant).

## Bytecode compiler (M2b1)

Implemented under `src/jq/` (still no VM execution, `--run-tests` runner,
runtime builtin bodies, or module linker):

- `bind.blood` extensions (`bj.jq.bind`): `block_bind_library` (reverse binder
  iteration, `<lib>::` prefixing, `STORE_GLOBAL` `OP_HAS_VARIABLE|OP_HAS_CONSTANT`
  flag override to `OP_HAS_VARIABLE|OP_HAS_BINDING`, returns body without
  joining binder), `block_mark_referenced`/`block_drop_unreferenced` (worklist
  backward reachability from `TOP` through bound targets and `arglist`/`subfn`,
  dropping unreferenced top-level self-bound definitions),
  `block_take_imports` (consumes leading `MODULEMETA`/`DEPS` and returns a
  `ConstPool` slot for the JSON array of `DEPS` metadata), `block_list_funcs`
  (insertion-ordered dedup of `name/arity`, optional `_` omission) and
  `gen_cbinding` (prepends `CLOSURE_CREATE_C` binders with `nformals=nargs-1`).
- `builtins.blood` (`bj.jq.builtins`): complete `NativeBuiltin` enum/table for
  all 136 C entries of `builtin.c`'s `function_list` (libm entries, binops,
  native functions; stable index order, `nargs` includes implicit input,
  `native_by_name`/`native_table`/`native_info`/`native_index`/`native_from_index`)
  plus the five bytecoded builtins (`empty/0`, `not/0`, `path/1`, `last/1`,
  `range/2`, rebuilt with jq's exact `gen_function`/`gen_condbranch`/`gen_last_1`
  shapes). `BUILTIN_JQ` embeds jq 1.8.2 `src/builtin.jq` verbatim (9631 bytes,
  parsed as `<builtin>` with locfile id 1, 103 public defs). `builtins_bind`
  mirrors `builtin.c`: parse prelude, bind bytecoded builtins, prepend
  `gen_cbinding` entries, synthesize `def builtins` from the exact 226-entry
  `block_list_funcs(...,1) + "builtins/0"` array, then
  `block_bind_referenced(..., OP_IS_CALL_PSEUDO)` against the program.
- `bytecode.blood` (`bj.jq.bytecode`): flat-indexed `Program`/`Bytecode`
  representation (root at index 0; `code: Vec<u16>`, per-function constant
  slot array into `Program.consts`, `nlocals`, `nclosures`, `params`,
  `locals`, `name`, `parent`, `nsubfunctions`, `subfunctions` indices; shared
  `cfuncs` table with `native` id; `ARG_NEWCLOSURE=0x1000`;
  `op_code`/`code_op`, `bytecode_operation_length` matching `bytecode.h`
  lengths including `CALL_JQ`/`TAIL_CALL_JQ` `2*nargs`, accessors and
  `dump_disassembly(program, indent)`). The disassembler port prints PC
  `%04d`, branch target PCs, compact constant JSON, `$local:var` + `^level`,
  `CALL_JQ`/`CALL_BUILTIN` operands, `[params: ...]` headers and indented
  `<name>:<idx>:` subfunction headers exactly like `bytecode.c`; no trailing
  CLI blank line.
- `compile.blood` (`bj.jq.compile`): `CompileArgs` (named globals name ->
  `ConstPool` slot with last-wins lookup; `add_named_str`, `add_named_json`,
  `set_named`, optional explicit `$ENV` slot, `use_process_env` flag;
  default lazy process `$ENV` object built from `std.os.environ_bytes()`,
  entry-containing-`=` split and jq-sanitized strings; `$ARGS` resolves as a
  normal named global), `CompileResult`, and `jq_compile(move parse_result,
  args)`. Pipeline: preserve parse errors, enforce `block_has_main`
  (`Top-level program not given (try ".")`), `block_drop_unreferenced`,
  `builtins_bind`, iterative `expand_call_arglist` (ENV/args resolution,
  exact unbound `$var`, `name/arity`, break diagnostics, CALL_JQ
  arg transposition, CALL_JQ->CALL_BUILTIN with right-to-left `gen_subexp`
  prelude and `intval=args+1`), iterative pass 1 (PC assignment, variable
  indices, `nlocals=maxvar+2`, function/closure indices, 4096 local-function
  and parameter limits, `>0xFFFF` byte diagnostic), pass 2 subfunction
  worklist (closure parameter indices/levels, shared cfunc table), pass 3
  emission (`CALL_JQ`/`TAIL_CALL_JQ` closure levels + `ARG_NEWCLOSURE`,
  `CALL_BUILTIN` cfunc index, `STORE_GLOBAL`, branch forward offsets,
  constants), then iterative TCO `optimize_program`/`optimize` following
  `RET` through unconditional `JUMP` chains with no level-0 callee/argument
  closure.
- Tests: `bind_tests.blood` (7), `builtins_tests.blood` (5, including the
  complete 136-entry native table fixture, verbatim prelude parse count and
  compiled 226-entry `builtins` constant array), `bytecode_tests.blood` (5,
  opcode roundtrip/length/accessors/STORE_GLOBAL/CALL_JQ-level disasm),
  `compile_tests.blood` (12: TCO disasm + direct `optimize_program` jump
  chains/level-0 cases, constant folding line counts, parse-error/no-main
  preservation, args/ARGS/shadowing, explicit/process/disabled ENV,
  generated 4097-arg and 4097-param limit diagnostics and 13999-term
  too-long function diagnostic). `scripts/gen-compile-cases.sh` regenerates
  `compile_corpus_tests.blood` from `.ref/jq-1.8.2`: 850 module-free upstream
  normal programs + 24 curated extras have exact `dump_disassembly`
  byte-for-byte parity (874 total), 1 `$ENV` program is checked for compile
  success (851 module-free normal programs total; 9 module-import programs
  are excluded for M2c), and 14 compile-phase `%%FAIL`/probe programs match
  reference error messages byte-for-byte. Committed tests never invoke the
  reference binary.
- Deviations/notes: module linker/import resolution remains M2c (leading
  `MODULEMETA`/`DEPS` stay in the IR if such a program is compiled directly;
  module imports are not resolved); `$ENV` from the process omits entries
  without `=` and empty-key entries via `std.os.environ_bytes()` (jq deletes
  no-`=` keys and would keep a literal `=value` key); explicit
  `CompileArgs.set_env_slot` is a test/CLI extension and takes precedence over
  process env; `jq_compile` consumes its `ParseResult` by `move`; on the
  4097-param two-function probe the reference reports "function has too many
  parameters (max 4095)" plus the caller local-function error and then trips
  a `jv_mem_calloc` assertion, while bj reports the same two errors without
  crashing; libm entries match the macOS jq 1.8.2 build's `libm.h` list
  (including `jn`/`yn`); `block_take_imports` returns a `Result` slot instead
  of an owned JSON value; compile diagnostics at limit/long-function points
  use the main locfile/unknown-location formatting exactly as `compile.c`.

## VM + test runner (M2b2a)

Implemented under `src/jq/` and `src/value/`:

- `src/value/arena.blood` additions (`bj.value`): `clone_into(src, v,
  dst) -> Val` deep-copies values between heaps iteratively (explicit task
  stack; handles 10000+ depth) preserving exact kinds/bits: native f64 bits
  (NaN payloads, -0), literal decNumber blobs byte-for-byte, string bytes
  including NUL, array contents and insertion-ordered object entries.
  `array_offset(h, v)` exposes the jq array-handle slice offset used by
  `jv_set`'s size-limit check. `src/value/clone_tests.blood` covers scalars,
  literals, slices, deep arrays/objects and cross-heap cloning.
- `src/jq/vops.blood` (`bj.jq.vops`): ports `jv_aux.c` with exact jq
  semantics/error strings: `jv_get` (object/array indexes with NaN and float
  truncation, negative and out-of-range nulls, `parse_slice` start floor/end
  ceil rounding, string codepoint slices, array subsequence indexes, null
  passthrough, `Cannot index` errors), `jv_set` (null auto-vivification,
  negative/NaN/too-large indexes, array slice splice assignment with array
  replacement check, string-slice and field-update errors), `jv_has`,
  iterative `jv_getpath`/`jv_setpath`/`jv_delpaths` (10000 path depth limit,
  sorted stable path deletion, `delpaths([[]]) -> null`, array negative/
  slice/NaN deletion keys, object/array/scalar delete errors), and `jv_dels`
  (including `(int)` truncation for fractional keys). `vops_tests.blood`
  covers the probed edge cases and exact error messages.
- `src/jq/native.blood` (`bj.jq.native`): minimal C-builtin dispatch with
  `IoState`, `NativeCtx`, `PathUpdate`, `NativeResult` (`Value`, `Empty`,
  `Error(payload)`, `Halt`) and `NativeOutcome`. Implemented: all internal
  binops (`_plus`..`_greatereq`, `_negate`), `error/0`, `type/0`, `length/0`
  (array/object/string/number literal abs/null), `utf8bytelength/0`,
  `tostring/0`, `tojson/0`, `fromjson/0` (`jv_parse_sized` error suffix
  `(while parsing '...')`), `tonumber/0` (literal-preserving, NUL/whitespace
  rules), `toboolean/0`, `keys/0`, `keys_unsorted/0`, `has/1`, `contains/1`,
  `getpath/1` (with `_jq_path_append` identity/path tracking), `setpath/2`,
  `delpaths/1`, `infinite/0`, `nan/0`, `isinfinite/0`, `isnan/0`,
  `isnormal/0` (C `isnormal` via f64, so huge literals count as non-normal),
  `have_decnum/0`, `have_literal_numbers/0`, `halt/0`, `halt_error/1`,
  `input/0` (no callback -> error `"break"`), `debug/0` and `stderr/0`
  (silent pass-through), and `format/1` for `"text"`/`"json"` (needed for
  string interpolation and `@text`/`@json`). Other native ids return
  `"<name>/<arity> not implemented"`; known formats (`base64`, `uri`, `csv`,
  etc.) are left unimplemented for M2b2b. `native_tests.blood` covers the
  implemented batch and error formatting.
- `src/jq/vm.blood` (`bj.jq.vm`): jq 1.8.2 backtracking VM modeled on
  `execute.c`/`exec_stack.h`. `Program` constants stay in `Program.consts`
  and are lazily cloned into the document heap per constant slot
  (`Vec<ConstSlot>` cache keyed by pool slot); `Vm.start` clears the cache
  (per-document invalidation), resets execution state and pushes the root
  frame + initial fork. The stack is a unified cactus forest in one
  `Vec<StackSlot>` (`Data`/`Frame`/`Fork` with `prev` indices and `NONE`
  sentinel) plus frame var/closure side pools; `stack_restore` pops data/
  frames newer than the top fork, restores data/frame/path length/
  `value_at_path`/`subexp_nest`, and returns the fork PC. PC indices are
  16-bit code-unit offsets within the current frame's function.
  Implemented all executable opcodes (TOP, LOADK, DUP, DUPN, DUP2,
  PUSHK_UNDER, POP, LOADV, LOADVN, STOREV, STOREVN, STORE_GLOBAL, APPEND,
  INSERT, INDEX/INDEX_OPT, EACH/EACH_OPT, RANGE, SUBEXP_BEGIN/END,
  PATH_BEGIN/END, JUMP/JUMP_F, FORK, TRY_BEGIN/TRY_END, DESTRUCTURE_ALT,
  BACKTRACK, ERRORK, GENLABEL, CALL_BUILTIN, CALL_JQ, TAIL_CALL_JQ, RET) and
  all ON_BACKTRACK handlers, with error wrap-depth tracking emulating jq's
  nested-invalid `TRY_END`/`TRY_BEGIN` #1859 behaviour, `TRY_BEGIN` unwrap vs
  catch, `DESTRUCTURE_ALT` alternates, tail-call frame reuse only when stack
  permits, path tracking (`path_intact`, `path_append`, `getpath` path
  extend), `GENLABEL` `{"__jq": N}` objects and lazy const identity per
  document. Public API: `Vm.new(program)`, `Vm.start(input)`,
  `Vm.next(mut vm, mut heap, mut io) -> Next` (`Value|Done|Error(VmError{
  payload, wrap })|Halted`), `is_halted`, `exit_code`, `error_message`,
  `program_disassembly`, `set_debug_trace`. `vm_tests.blood` covers
  generators/backtracking, pipes/comma, index/each/slices/optional, try/catch
  including downstream wrapping and `error(null)`, reduce/foreach with
  empty/multi updates, path/paths/update assignments (`=`, `|=`, `+=`, `del`,
  `?//`), labels/break, closures/higher-order/value params, recursion/TCO
  with and without forkpoints, halt/halt_error, constant materialization and
  reset across documents, deep values, and native builtins.
- `src/jq/testrunner.blood` (`bj.jq.run_tests`): ports `jq_test.c`
  `run_jq_tests` (lines 1-271) over in-memory text. Implements `#`/blank
  line skipping, `%%FAIL`/`%%FAIL IGNORE MSG` with last `jq: error...`
  compile-callback message capture and sequential prefix matching (including
  newline skipping and extra/mismatch diagnostics), line-number tracking,
  `jq_parse` C-string/one-value input/expected parsing, `jv_equal` plus
  dump/reparse check, insufficient/superfluous/mismatch diagnostics, exact
  compile-failure stderr and summary text, `--skip`/`--take` quirks
  (`Skipped N tests`, `Hit the number of tests limit`, skip-past-EOF warning
  and exit 2), summary `P of T tests passed (I malformed, S skipped)`,
  verbose disassembly block, and exit codes 0/1/2. Public API:
  `TestOptions`, `TestRun`, `run_tests_text`, `atoi`, `split_lines`,
  `is_skipline`, `is_fail_line`, `is_check_msg_line`, `strip_trailing_nl`.
  `run_tests_tests.blood` covers helpers plus full mixed/pass/malformed/
  skip-take/verbose runs; synthetic `%%FAIL` outputs match the reference
  byte-for-byte.
- `src/main.blood`: CLI wiring for `jq [-L dir]... [--debug-dump-disasm|
  --debug-trace] --run-tests [--skip N] [--take N] [FILE...]` (`-Ldir` and
  `-L dir`, multiple `-L`, stdin when no files, missing-file/per-arg errors,
  exit codes); `--version`/`-V` and the M0 stub for everything else remain.
  The runner module file is named `src/jq/testrunner.blood` (namespace still
  `bj.jq.run_tests`) because Blood classifies `*_tests.blood` as test-only
  and excludes such files from `blood build`.
- Verification: `blood check`, `blood lint` (0 findings), `blood test`
  (161 tests passing, 126 previous + 35 new), `blood build -o jq`,
  `./jq --version`. Against upstream tests (M2b2a partial builtins):
  `./jq --run-tests tests/upstream/jq.test` passes 459 of 557 tests
  (13 malformed: 9 module/import compile failures for M2c, 1 module
  `%%FAIL` expected compile failure that compiles without module loading,
  2 superfluous-result cascades and 1 input-invalid cascade after earlier
  missing-builtin insufficient-result tests; remaining failures from missing
  native builtins:
  formats/uri/csv/etc., regex/match, dates/strftime/mktime, sort/group/
  unique/bsearch/min/max, startswith/endswith/split/explode/implode/trim/
  _strindices, libm math functions, modulemeta, transpose/ascii_upcase and
  their cascades), `base64.test` 0/10 and `uri.test` 0/20 (format builtins
  deferred to M2b2b). `scripts/run-upstream-tests.sh jq` stages and runs the
  suite with the expected failure. Deviations: Blood stack cap is an
  explicit 4M slot limit returning `Stack overflow` instead of jq's
  INT_MAX abort; VM debug trace printing is deferred (the flag is accepted
  and runner prints disassembly); runner reads whole files via
  `std.sys.Fs.read_regular_bounded` (1 GiB cap) and reports
  `fopen: No such file or directory` for any read failure; `jq_test.c`'s
  built-in self-test blocks after line 271 and the C runner's 4096-byte
  fgets chunking are not ported yet; `format/1` implements only text/json
  and returns a clear not-implemented error for other known formats.

## Core builtins (M2b2b)

Implemented the remaining core native builtins and ported jq 1.8.2 string,
format, collection and libm semantics on top of the M2b2a VM/runner:

- `src/jq/native_util.blood` (`bj.jq.native_util`): shared exact
  `type_error`/`type_error2` formatting (30-byte `dump_trunc`), C-string
  format prefix matching (`cstr_eq`, so `"json\u0000junk"` matches `json`
  like `strcmp`), owned string-byte copies and `f_tostring` as a value.
- `src/jq/formats.blood` (`bj.jq.formats`): `format/1` for every jq 1.8.2
  format — `text`, `json`, `csv`, `tsv`, `html`, `uri`, `urid`, `sh`,
  `base64`, `base64d`. Ports `builtin.c`'s `escape_string` (NUL always
  `\0`; CSV doubles `"`, TSV escapes tab/CR/LF/backslash, HTML entities,
  `@sh` `'\''`), CSV/TSV array-only and per-element errors (both use
  `is not valid in a csv row`), NaN -> empty cells, literal-preserving number
  dumps, URI unreserved bytes and uppercase `%XX`, `@urid` hex validation and
  full decoded UTF-8 validation, `@base64` padding, `@base64d` stopping at
  the first `=`, optional padding, invalid/trailing-byte errors and
  `string_from_bytes` UTF-8 sanitization, and unknown-format messages
  preserving the format bytes.
- `src/jq/strings.blood` (`bj.jq.strings`): `startswith/1`, `endswith/1`,
  `split/1` (empty separator -> codepoints; non-empty byte search with
  trailing-empty element), `explode/0`, `implode/0` (truncation toward zero,
  out-of-range/surrogate -> U+FFFD, NaN/non-number errors), `_strindices/1`
  (overlapping byte matches mapped to codepoint indices, empty needle -> `[]`),
  `trim/0`, `ltrim/0`, `rtrim/0` using jq's Unicode White_Space set.
- `src/jq/sortlib.blood` (`bj.jq.sortlib`): iterative stable bottom-up merge
  sort using `bj.value.cmp` with original-index stability (no XS/recursion);
  `sort/0`, `_sort_by_impl/1`, `_group_by_impl/1` (adjacency groups via
  `bj.value.equal`), `unique/0`, `_unique_by_impl/1`, `min/0`, `max/0`,
  `_min_by_impl/1`, `_max_by_impl/1` (first-min / last-max tie handling,
  `null` on empty, exact `cannot be iterated over` / `have wrong length` /
  `cannot be sorted...` errors), `bsearch/1` binary search with exact
  `cannot be searched from` error. Comparison/equality depth failures map to
  `Comparison too deep` / `Equality check too deep`.
- `src/jq/mathlib.blood` (`bj.jq.mathlib`) + dispatch in `src/jq/native.blood`:
  all `builtin.c` libm entries. `std.f64` backs `acos`, `asin`, `atan`,
  `atan2`, `cbrt`, `cos`, `cosh`, `exp`, `exp2`, `floor`, `ceil`, `hypot`,
  `ln`/`log`, `log10`, `log2`, `log1p`, `pow`, `sin`, `sinh`, `sqrt`, `tan`,
  `tanh`, `erf`, `erfc`, `expm1`, `fabs`, `round`, `trunc`, `fma`,
  `copysign`, `max`/`min`, plus `nearbyint`/`rint` (ties-to-even). Pure-Blood
  helpers implement `acosh`, `asinh`, `atanh`, `exp10`, `fmod` (exact
  Sterbenz-scaling loop), `remainder`/`drem` (nearest-even tie via quotient
  parity), `fdim`, `fmax`/`fmin`, `nextafter`/`nexttoward` (bit stepping),
  `ldexp`/`scalb`/`scalbln`, `logb`, `significand`, `modf`, `frexp`,
  Lanczos `tgamma`/`gamma`/`lgamma`/`lgamma_r`, and Bessel `j0`/`j1`/`y0`/
  `y1`/`jn`/`yn`. Unary math validates input with `type_error(x, "number
  required")`; binary libm ignores `.` and validates args left to right;
  `fma` takes three args; `modf`/`frexp`/`lgamma_r` return `[value, aux]`.
- Runtime/IO: `IoState` gained `search_list`, optional `input_filename`/
  `input_line_number` and origin attrs (still a mutable context, no longer
  `Copy`). `native.call` and `Vm.next` now require `std.sys.Env` (for
  `env/0` via `std.os.environ_bytes`: first `=` splits key/value; no `=` ->
  `null` value; jq string sanitization). In `--run-tests` mode (no input
  callback) `input_filename` -> `null`, `input_line_number` -> error
  `Unknown input line number`, `get_search_list` -> populated from
  `TestOptions.lib_dirs` (empty by default), `get_prog_origin`/
  `get_jq_origin` -> empty (attrs unset). `debug`/`stderr` remain silent
  pass-throughs; `halt`/`halt_error` behavior unchanged and matched the
  reference runner.
- `src/jq/testrunner.blood`: seeds `io.search_list` from `opts.lib_dirs`.
  `src/jq/vm.blood`: `Vm.next` needs `std.sys.Env` and passes `io` to
  `bj.jq.native.call`. No operator/vops fixes were needed.
- Tests: `src/jq/native_tests.blood` updated its dispatched-builtin
  assertions; new `src/jq/core_builtins_tests.blood` adds 148 reference-
  derived assertions (embedded expectations, no reference binary at test
  time) covering all formats/errors, strings/implode edge cases,
  sort/group/unique/min/max/bsearch, math, and runtime context.
- Verification (final): `blood check` ok, `blood lint` 0 findings,
  `blood test` 166/166 passing, `blood build -o jq` ok, `./jq --version` ->
  `jq-1.8.2`. Upstream suites: `base64.test` 10/10; `uri.test` 20/20;
  `jq.test` 523 of 551 passed (11 malformed). Remaining 28 failing entries
  are all deferred categories: 15 date/time tests (`strftime`, `strflocaltime`,
  `mktime`, `gmtime`, `strptime`, lines ~1843-1897 and line 2548, plus the
  line-2551 input-invalid cascade from the deferred `strflocaltime`), 10
  module linker/import tests (lines 1900-1929, 1982, 1993) and 3 `modulemeta`
  tests (lines 1969-1977). `optional.test` 0/2 (dates); `man.test` 228/231
  with the staged runner (remaining 3 are date/strptime tests; direct
  invocation without `PAGER=less` also misses the 2 `env.PAGER` examples).
  `scripts/run-upstream-tests.sh base64 uri` passes both suites.
- Deviations/risks: `std.f64`-backed libm functions can differ from macOS
  libm by 1 ULP on a few inputs (e.g. `acos`, `asin`, `atan`, `cbrt`,
  `exp2`, `erf`; upstream jq tests round to 6 decimals and pass). Bessel
  `j0/j1/y0/y1/jn/yn` use Numerical Recipes approximations (~1e-8) and
  gamma/lgamma use Lanczos (~1e-15), not bit-identical to libm; `lgamma_r`
  at poles returns sign `1` where the C reference leaves an indeterminate
  sign. Oniguruma regex (`_match_impl`), date/time builtins, module
  linker/`modulemeta`, and full CLI remain deferred to their milestones;
  origin attrs and `-L` realpath handling are placeholders until M2c.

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
