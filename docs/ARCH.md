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
- [Module linker, regex, and date/time](ARCH-linker-builtins.md) — module
  linker (M2c1), regex builtin (M2c2a), date/time builtins (M2c2b).
