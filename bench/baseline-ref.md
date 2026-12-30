# Benchmark report

- Machine: Apple M2, macOS 27.0 (26A428), arm64, 8 CPUs, 8.0 GiB RAM
- Python: 3.14.5
- Generated: 2026-12-30T21:26:49Z
- ref: `.ref/jq-1.8.2` — `jq-1.8.2`
- ours: `jq` — not selected
- Runs/workload: 3; warmup: 1; RSS measured: yes (/usr/bin/time); output check: no; startup iterations: 200

## Datasets

| Dataset | Size (MB) | Bytes |
|---|---:|---:|
| `deep.json` | 0.01 | 10014 |
| `large_array.json` | 20.53 | 20533926 |
| `ndjson.jsonl` | 29.80 | 29800493 |
| `nested.json` | 5.02 | 5020915 |
| `numbers.json` | 5.01 | 5012814 |
| `small.json` | 0.45 | 446472 |
| `small_text.txt` | 0.00 | 3717 |
| `strings.txt` | 10.00 | 10000066 |
| `wide_object.json` | 4.94 | 4938122 |

## Workloads

| Workload | Category | Input | Command |
|---|---|---|---|
| `parse_compact` | parse | `bench/data/large_array.json` | `jq -c . bench/data/large_array.json` |
| `parse_pretty` | parse | `bench/data/large_array.json` | `jq . bench/data/large_array.json` |
| `parse_sorted` | parse | `bench/data/large_array.json` | `jq -S -c . bench/data/large_array.json` |
| `parse_ascii` | parse | `bench/data/large_array.json` | `jq -a -c . bench/data/large_array.json` |
| `field_names` | path | `bench/data/large_array.json` | `jq -c '.[].name' bench/data/large_array.json` |
| `map_ids` | path | `bench/data/large_array.json` | `jq -c 'map(.id)' bench/data/large_array.json` |
| `select_active` | aggregate | `bench/data/large_array.json` | `jq -c '[.[] | select(.active)] | length' bench/data/large_array.json` |
| `score_add` | aggregate | `bench/data/large_array.json` | `jq -c 'map(.score) | add' bench/data/large_array.json` |
| `reduce_score` | aggregate | `bench/data/large_array.json` | `jq -c 'reduce .[] as $x (0; . + $x.score)' bench/data/large_array.json` |
| `sort_by_score` | aggregate | `bench/data/large_array.json` | `jq -c 'sort_by(.score)' bench/data/large_array.json` |
| `group_by_active` | aggregate | `bench/data/large_array.json` | `jq -c 'group_by(.active)' bench/data/large_array.json` |
| `unique_by_id` | aggregate | `bench/data/large_array.json` | `jq -c 'unique_by(.id)' bench/data/large_array.json` |
| `keys_wide` | aggregate | `bench/data/wide_object.json` | `jq -c keys bench/data/wide_object.json` |
| `to_entries_wide` | aggregate | `bench/data/wide_object.json` | `jq -c to_entries bench/data/wide_object.json` |
| `name_lengths` | string | `bench/data/large_array.json` | `jq -c 'map(.name | length)' bench/data/large_array.json` |
| `csv_selected` | string | `bench/data/large_array.json` | `jq -c '.[] | select(.active) | [.id, .name, .score] | @csv' bench/data/large_array.json` |
| `regex_test` | string | `bench/data/small.json` | `jq -c 'map(.name | test("a+"))' bench/data/small.json` |
| `gsub` | string | `bench/data/small.json` | `jq -c 'map(.name | gsub("a"; "A"))' bench/data/small.json` |
| `numbers_compact` | numbers | `bench/data/numbers.json` | `jq -c . bench/data/numbers.json` |
| `numbers_tostring` | numbers | `bench/data/numbers.json` | `jq -c '.[] | tostring' bench/data/numbers.json` |
| `raw_lines` | stream | `bench/data/strings.txt` | `jq -R -c . bench/data/strings.txt` |
| `stream_nested` | stream | `bench/data/nested.json` | `jq --stream -c . bench/data/nested.json` |
| `ndjson_compact` | stream | `bench/data/ndjson.jsonl` | `jq -c . bench/data/ndjson.jsonl` |
| `slurp_numbers` | stream | `bench/data/numbers.json` | `jq -s -c . bench/data/numbers.json` |
| `startup_200` | startup | `(none)` | `jq -n 1 # x200 per sample` |

## Results

| Engine | Workload | Category | Median ms | Min ms | MAD ms | MB/s | Peak RSS (MiB) |
|---|---|---|---:|---:|---:|---:|---:|
| ref | `parse_compact` | parse | 1051.53 | 1016.54 | 26.23 | 19.5 | 99.3 |
| ref | `parse_pretty` | parse | 1285.48 | 1283.76 | 1.72 | 16.0 | 99.3 |
| ref | `parse_sorted` | parse | 1086.95 | 1083.10 | 3.85 | 18.9 | 99.4 |
| ref | `parse_ascii` | parse | 1119.69 | 1108.58 | 0.27 | 18.3 | 99.3 |
| ref | `field_names` | path | 711.81 | 709.38 | 1.44 | 28.8 | 96.2 |
| ref | `map_ids` | path | 185.50 | 183.29 | 2.22 | 110.7 | 96.9 |
| ref | `select_active` | aggregate | 188.81 | 183.95 | 0.45 | 108.8 | 96.3 |
| ref | `score_add` | aggregate | 187.60 | 186.71 | 0.88 | 109.5 | 96.8 |
| ref | `reduce_score` | aggregate | 193.65 | 186.71 | 6.70 | 106.0 | 96.2 |
| ref | `sort_by_score` | aggregate | 1183.72 | 1157.69 | 9.05 | 17.3 | 101.8 |
| ref | `group_by_active` | aggregate | 1108.20 | 1106.66 | 1.55 | 18.5 | 101.6 |
| ref | `unique_by_id` | aggregate | 1078.29 | 1074.91 | 3.37 | 19.0 | 101.8 |
| ref | `keys_wide` | aggregate | 110.04 | 109.56 | 0.11 | 44.9 | 62.1 |
| ref | `to_entries_wide` | aggregate | 364.41 | 364.18 | 0.23 | 13.6 | 87.8 |
| ref | `name_lengths` | string | 204.82 | 202.82 | 2.00 | 100.3 | 96.9 |
| ref | `csv_selected` | string | 615.18 | 615.02 | 0.06 | 33.4 | 97.5 |
| ref | `regex_test` | string | 10.22 | 10.10 | 0.07 | 43.7 | 5.2 |
| ref | `gsub` | string | 284.37 | 279.57 | 4.53 | 1.6 | 6.4 |
| ref | `numbers_compact` | numbers | 107.24 | 102.58 | 2.13 | 46.7 | 35.5 |
| ref | `numbers_tostring` | numbers | 376.96 | 370.23 | 6.73 | 13.3 | 35.9 |
| ref | `raw_lines` | stream | 541.37 | 538.76 | 1.07 | 18.5 | 3.1 |
| ref | `stream_nested` | stream | 400.13 | 399.64 | 0.49 | 12.5 | 3.0 |
| ref | `ndjson_compact` | stream | 1535.13 | 1527.10 | 8.03 | 19.4 | 2.8 |
| ref | `slurp_numbers` | stream | 102.32 | 102.06 | 0.23 | 49.0 | 35.6 |
| ref | `startup_200` | startup | 3.71 | 3.71 | 0.01 | - | 2.7 |

- `startup_200`: values are per-invocation averages over 200 `jq -n 1` runs; RSS is sampled from one invocation.
