# bj

Blood-language reimplementation of **jq 1.8.2**, targeting a drop-in `jq` CLI
(CLI + jq language; no `libjq` C ABI).

## Status: M1b JSON layers (CLI still M0 stub)

- Blood package `bj` builds a placeholder `jq` binary:
  `./jq --version` prints `jq-1.8.2` (exit 0); other invocations currently fail
  with exit 2 and a stub message.
- M1a value layer (`src/value/`): arena values, literal-preserving decNumber
  numbers, UTF-8 helpers and differential corpus tests.
- M1b JSON layer (`src/json/`): resumable strict JSON parser matching jq
  1.8.2 acceptance/errors/positions and iterative serializer with compact,
  pretty/indent/tab, sorted-key and ASCII options; differential corpus plus
  targeted depth/edge tests.
- Vendored Oniguruma (jq-1.8.2 submodule commit
  `4ef89209a239c1aea328cf13c05a2807e5c146d1`) and decNumber (copied from
  jq-1.8.2 `vendor/decNumber`) compile statically through Blood FFI.
  `blood test` exercises `onig_new`/`onig_search` and
  `decNumberFromString`/`decNumberAdd`/`decNumberToString`.
- Upstream jq 1.8.2 tests copied verbatim to `tests/upstream/`;
  `scripts/run-upstream-tests.sh` stages and runs all 9 upstream suites with
  `JQ=<binary>`. It reports 0/9 pass with the M0 stub (expected) and 9/9 pass
  when pointed at the reference jq 1.8.2 binary.
- Reference jq 1.8.2 binary: `.ref/jq-1.8.2` (gitignored).
- Upstream jq-1.8.2 source checkout: `/tmp/jq-1.8.2` (tag `jq-1.8.2`).

