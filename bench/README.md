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

