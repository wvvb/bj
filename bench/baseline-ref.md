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

