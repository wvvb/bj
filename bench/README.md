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

