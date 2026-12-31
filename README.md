# bj

> **Experimental.** bj is pre-alpha software under active development.
> Behavior, flags, output, performance, and APIs may change without notice.
> It is not ready for production use.

bj is a native reimplementation of the [jq 1.8.2](https://github.com/jqlang/jq)
CLI written in [Blood](https://github.com/anomalyco/blood), a systems
programming language. It is a drop-in replacement for the `jq` command: the
same filter language, flags, error messages, exit codes, and JSON output,
compiled to a single binary.

Performance comes from a SIMD JSON parser/serializer, arena-allocated values,
fused execution plans (FastPlan), and optional parallel document processing.
The same engine is available as `libbj`, a native C ABI library with a Rust
wrapper crate.

## Install

**No Homebrew formula yet — coming soon.** For now, build from source.

Prerequisites: the Blood toolchain and Clang 16+ on macOS 15+ (arm64) or Linux
(x86_64-v3 or arm64).

```sh
# install Blood
curl -fsSL https://blood-lang.org/install.sh | sh
export PATH="$HOME/.blood/bin:$PATH"

# clone and build
git clone https://github.com/wvvb/bj && cd bj
blood build -o jq
./jq --version
```

This is all a dev needs: there are no runtime dependencies beyond
libc/libSystem (Oniguruma and decNumber are compiled statically into the
binary).

## Usage

```sh
./jq '.users[] | .name' data.json
echo '{"a":[1,2,3]}' | ./jq -c '.a | add'
./jq --parallel=8 -c '.' big.ndjson > out.ndjson
```

`--parallel` is opt-in (`--parallel` or `--parallel=N`) and currently applies
to a single explicit multi-document file; other modes use the sequential path.

## Compatibility

bj targets jq 1.8.2 semantics byte for byte:

- **9/9** upstream jq 1.8.2 test suites pass unchanged, including `jq.test`,
  `man.test`, `shtest`, and the UTF-8, regex, base64, and URI suites.
- **199/199** curated CLI differential cases match jq 1.8.2 stdout, stderr, and
  exit codes.
- **370+** Blood tests cover the parser, numbers, objects, VM, module linker,
  regex, date/time, parallel pipeline, and memory pinning.

## Performance

Measured against jq 1.8.2 on an Apple M2 (8 cores, 8 GB RAM):

| Workload | jq 1.8.2 | bj |
|---|---:|---:|
| 30 MB NDJSON, `-c .` | 1534 ms | **42.9 ms** sequential (36×) |
| 30 MB NDJSON, `--parallel=8 -c .` | 1534 ms | **14.1 ms** (109×) |
| 20.5 MB JSON array, `-c .` | 1049 ms | **30.4 ms** (34.5×) |
| 3 GiB NDJSON, `-c .` | ~165 s (extrapolated) | **9.46 s** sequential · **1.98 s** `--parallel` auto (~83×) |
| 24-workload geometric mean | — | **~7.1×** (before latest fast paths) |

- jq's 3 GiB figure is extrapolated from its measured ~19.4 MB/s.
- Peak RSS stays around 3–12 MB on the 3 GiB NDJSON workload.
- These identity/JSON numbers use a strict canonical-JSON fast path; general
  filters are slower but typically 4–14× faster (e.g. `sort_by` ~10×,
  `map`/`select`/`reduce` ~4×).

## Development

```sh
blood check
blood test
blood lint
scripts/run-upstream-tests.sh   # 9 upstream jq 1.8.2 suites
scripts/diff-cli.sh             # 199 CLI differential cases vs jq 1.8.2

# benchmarks (default data ~72 MiB; never generates giant files)
python3 bench/gen_data.py
./bench/run.sh --engine both

# opt-in giant datasets via the Blood streaming generator (~70 GB free;
# see bench/README.md)
bench/gen_huge.sh all
./bench/run.sh --manifest bench/workloads-huge.txt --engine both
```

## libbj

`libbj` exposes the same engine as a native C ABI library with a Rust wrapper
crate in [`bindings/rust/`](bindings/rust/) and C/C++ ABI tests in
[`bindings/c/`](bindings/c/). It is a new `bj_*` ABI, not jq's `libjq` ABI.

```sh
scripts/build-libbj.sh
```

Builds `target/libbj/libbj.dylib` (`.so` on Linux), `target/libbj/libbj.a`,
`target/libbj/libbj.h`, and the committed generated header `include/libbj.h`
(do not edit). See [`docs/libbj.md`](docs/libbj.md) for the API, build steps,
and current limitations.

## Repository layout

- `src/` — Blood implementation (`value/`, `json/`, `jq/`, `cli/`).
- `tests/` — `upstream/` (jq 1.8.2 suites copied verbatim) and `cli/`
  (differential CLI cases).
- `bench/` — benchmark harness, workloads, and reference baseline.
- `vendor/` — vendored Oniguruma and decNumber; `time/` is bj's libc shim.
- `bindings/` — `libbj` bindings: Rust crates (`rust/libbj-sys`, `rust/libbj`)
  and C/C++ ABI tests (`c/`).
- `docs/` — architecture ([`ARCH.md`](docs/ARCH.md)), milestones
  ([`PLAN.md`](docs/PLAN.md)), and libbj docs.
- `scripts/` — upstream test runner, CLI diff harness, case generators.

## License

bj is released under the [MIT License](LICENSE).

Third-party components and licenses are listed in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md): jq 1.8.2 test suite and
documentation examples (MIT / CC BY 3.0), Oniguruma (BSD-2-Clause), and
decNumber (ICU License). Building from source also requires the Blood toolchain,
which is not bundled with bj.
