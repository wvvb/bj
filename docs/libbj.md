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
- [Bindings, limitations, and verification](libbj-bindings.md) — C usage,
  Rust bindings, limitations and differences from the `jq` CLI, and
  verification commands/results.
