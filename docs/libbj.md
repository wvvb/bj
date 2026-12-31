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
