# bj benchmark harness

Deterministic, low-noise measurement suite for comparing our Blood `jq`
against reference jq 1.8.2 (`.ref/jq-1.8.2`). It covers startup latency,
JSON parse/serialize, field/path extraction, filtering/aggregation, strings
and Unicode, big-number handling, and streaming/raw input, plus peak RSS.

## Quick start

```sh
python3 bench/gen_data.py                 # generate missing datasets (idempotent)
python3 bench/gen_data.py --force         # regenerate all data (byte-identical)
bench/run.sh --runs 3 --rss --out bench/baseline-ref.md --engine ref
bench/run.sh                              # both engines (ours auto-skips if CLI not ready)
bench/run.sh --engine ref --filter parse  # subset by category/name substring
bench/run.sh --filter keys_wide --check   # output-hash comparison (not timed)
```

`bench/run.sh` is a thin wrapper around `python3 bench/bench.py`; run it from
the repo root or anywhere else (paths are resolved from the script location).

### Current status of `./jq`

`./jq` is still the M0 bootstrap stub: `--version` works, filters return exit
2. The runner probes `ours` with `./jq -n 1`; a nonzero probe prints

```
ours: CLI not ready (skip)
```

and continues benchmarking the reference engine. Once the CLI works, the same
command automatically benchmarks both engines interleaved. A missing binary or
a nonzero exit from a selected engine's workload (after the probe passes) is a
hard error, never silently skipped.

## Datasets

`python3 bench/gen_data.py` writes fixed-seed, deterministic files into
`bench/data/` (ignored by git via `bench/data/.gitignore`). `--force`
regenerates everything (~2 s); without `--force` existing files are skipped.
`--only NAME` generates one named file (repeatable). Generation is pure Python
stdlib and fixed per-file seeds, so repeated `--force` runs produce identical
SHA-256 hashes.

| Dataset | Size | Contents |
|---|---:|---|
| `large_array.json` | 20.53 MB | 32,000 objects: `id`, long ASCII/Unicode `name`, `active`, `score`, `tags` (sometimes `null`), nested `meta` (null note sometimes) |
| `nested.json` | 5.02 MB | mixed nested object/array document with long labels/text |
| `ndjson.jsonl` | 29.80 MB | one JSON object per line, 49,000 records |
| `numbers.json` | 5.01 MB | array of ints, floats, negatives, and 28-70 digit decimal literals / exponents |
| `strings.txt` | 10.00 MB | raw UTF-8 lines (ASCII, Unicode, empty, quoted/escaped, long lines) for `-R` |
| `wide_object.json` | 4.94 MB | JSON object with 50,000 keys |
| `deep.json` | 0.01 MB | alternating arrays/objects nested 2,500 deep (for manual depth tests) |
| `small.json` | 0.45 MB | 1,000 objects with regex-friendly names (used by regex/gsub workloads) |
| `small_text.txt` | 3.7 KB | small raw text for quick `-R` smoke checks |

Total generated data: ~72 MiB (~76 MB), well under the 300 MB budget.

`strings.txt` is the raw-input dataset (`-R`), and `small.json` is
intentionally used for regex workloads: `gsub` on the padded long-name
large array triggers pathological Oniguruma replacement behavior (~22 s) that
would dominate the suite without measuring anything useful.

### Giant datasets (opt-in)

For multi-GB streaming tests, `bench/gen_huge.blood` is an opt-in Blood-native
streaming generator, faster and lower-memory than Python for huge files. Run it
through the lazy release wrapper `bench/gen_huge.sh` (it builds the generator
on demand). It is deterministic, writes an exact decimal GB payload, and
streams to a temp file and atomically renames it into place. Existing
nonempty files are skipped unless `--force` is passed.

```sh
bench/gen_huge.sh ndjson 20          # bench/data/huge_20gb.ndjson (20 GB)
bench/gen_huge.sh ndjson 25          # bench/data/huge_25gb.ndjson (25 GB)
bench/gen_huge.sh deep 25            # bench/data/deep_nested_25gb.json (25 GB, depth 9000)
bench/gen_huge.sh array 10           # bench/data/array_10gb.json (10 GB)
bench/gen_huge.sh deep 25 bench/data/deep_nested_25gb_d4000.json --depth 4000
bench/gen_huge.sh all                # server bundle: 20 GB NDJSON, 25 GB NDJSON, 25 GB deep
```

The `ndjson`, `array`, and `deep` commands accept an explicit optional output
path. `deep` accepts `--depth N` (default 9000, under jq's depth limit). The
deep document alternates arrays and objects strictly through jq 1.8.2's parser
stack budget (depth 6533), then uses arrays for deeper levels up to the
configured depth so both `./jq` and `.ref/jq-1.8.2` parse it. `all` accepts
`--force` and writes the three server-bundle files above; the full bundle needs
roughly 70 GB of free disk space.

The optional `bench/workloads-huge.txt` manifest targets those files under
`bench/data/`:

```sh
bench/run.sh --manifest bench/workloads-huge.txt --engine ref
```

It is never the default manifest; normal runs, tests, and CI never generate or
benchmark giant data. Default `bench/gen_data.py` datasets and behavior are
unchanged.

## Workloads

`bench/workloads.txt` is a tab-separated manifest:
`category <TAB> name <TAB> dataset <TAB> jq-args` (`jq-args` is parsed with
`shlex.split`; the dataset path is appended as the last file argument).
`@startup` marks the startup-latency probe (`jq -n 1` repeated
`--startup-n` times, default 200; per-invocation time is reported).

25 workloads across categories:

- **parse** (large_array): `-c .`, `.` (pretty), `-S -c .`, `-a -c .`
- **path** (large_array): `.[].name`, `map(.id)`
- **aggregate**: `[.[] | select(.active)] | length`, `map(.score) | add`,
  `reduce .[] as $x (0; . + $x.score)`, `sort_by(.score)`,
  `group_by(.active)`, `unique_by(.id)` on large_array; `keys` and
  `to_entries` on wide_object
- **string**: `map(.name | length)`, `@csv` on active rows on large_array;
  `test("a+")` and `gsub("a"; "A")` on small.json
- **numbers**: `-c .` and `.[] | tostring` on numbers.json
- **stream**: `-R -c .` on strings.txt, `--stream -c .` on nested.json,
  `-c .` on ndjson.jsonl, `-s -c .` on numbers.json
- **startup**: 200 × `jq -n 1`

A full single run (`--runs 1 --warmup 0`) of the reference suite takes about
**15 s** on the M2 test machine. The four full-file parse/serialize workloads
alone take ~4.5 s, and reference jq serializes at roughly 20 MB/s; meeting a
strict 10 s bound with all 20 MB+ datasets and all listed workloads is not
possible on this reference build. Use `--filter` to iterate quickly, and
`--runs 3 --warmup 1 --rss` (~60 s) for recorded baselines.

## Runner options

```
--runs N        timed runs per workload (default 5)
--warmup [N]    untimed warmup runs per workload (default 1; 0 disables)
--engine E      ref | ours | both (default both)
--filter SUBSTR case-insensitive match on category or workload name
--json          emit JSON instead of Markdown
--rss           measure peak RSS via /usr/bin/time -l (macOS) / -v (Linux)
--check         compare ref and ours stdout hashes before timing
--out FILE      write the report to FILE instead of stdout
--startup-n N   invocations per startup sample (default 200)
--ref PATH      reference binary (default .ref/jq-1.8.2)
--ours PATH     our binary (default ./jq)
--manifest PATH workload manifest (default bench/workloads.txt)
```

### Measurement methodology and sensitivity

- **Timing**: `time.perf_counter()` around each child process; wall clock.
  Stdout is sent to `/dev/null`; stderr is captured only for error reporting
  (or by `--rss`).
- **Interleaving**: for each workload, each engine gets warmup runs, then timed
  runs alternate engine order (ref→ours on even runs, ours→ref on odd) so drift
  and thermal effects hit both engines similarly.
- **Warm cache**: warmup runs (default 1) ensure page cache and binary pages
  are warm before timed runs. This measures steady-state performance, not cold
  disk.
- **Stats**: median wall ms, min, MAD (median absolute deviation), plus stdev
  in JSON. Throughput is dataset bytes / median seconds using decimal MB
  (1 MB = 1,000,000 bytes).
- **RSS**: `--rss` wraps each timed invocation in `/usr/bin/time -l` on macOS
  (bytes) or `/usr/bin/time -v` on Linux (KiB). Reported value is the maximum
  peak RSS across timed runs (MiB). For the startup workload the timed loop is
  run unwrapped (so per-invocation timing does not include the wrapper) and RSS
  is sampled from one wrapped invocation. `time(1)` adds a small fixed
  overhead to non-startup wall times; compare runs with the same `--rss`
  setting.
- **Output check**: `--check` runs a separate non-timed pass that pipes stdout
  and hashes it incrementally with SHA-256 (plus byte count), then compares
  ref and ours. Pipe backpressure and hashing make check timings
  unrepresentative, so do not use `--check` runs as performance numbers. For
  `startup_200`, `--check` compares one invocation's output, not all 200.
- **Serializer cost**: jq's parse/serialize workloads include output
  formatting (pretty vs compact, `-S`, `-a`). With output to `/dev/null` this
  is purely CPU cost; throughput reflects whole-pipeline speed, not parse-only
  speed. Sorting/grouping workloads also serialize their full result array,
  which is a large fraction of their wall time (~20 MB/s serializer ceiling).
  Filter/workload names and commands are always printed in the report so
  before/after comparisons are unambiguous.
- **Errors**: missing engines/datasets, nonzero exits, RSS parse failures, and
  check mismatches all fail with a nonzero exit and the failing command/stderr.

## How M4 uses it

1. Keep the reference baseline in `bench/baseline-ref.md` (Apple M2, macOS
   27.0, jq 1.8.2, `--runs 3 --warmup 1 --rss`) as the fixed comparison point.
2. As M4 optimizations land, run:
   ```sh
   bench/run.sh --engine both --runs 5 --rss --check --out bench/m4-<label>.md
   ```
   Check median and min ms, MB/s, and peak RSS per category against the
   baseline. Interleaving makes ref and ours directly comparable in the same
   process/thermal window.
3. Optimize one category at a time with `--filter parse`, `--filter aggregate`,
   etc.; use `--check` (or default exit checks) to ensure visible behavior did
   not change.
4. Startup is tracked separately via `startup_200` (per-invocation ms); RSS
   deltas are most visible on `large_array` both parse/serialize and
   sort/group/unique workloads, and on `numbers`/`wide_object`.
