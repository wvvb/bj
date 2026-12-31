#!/bin/sh
# Regenerates src/json/corpus_tests.blood from the reference jq 1.8.2 binary.
# The generated test file is committed; `blood test` never invokes the reference.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
. "$SCRIPT_DIR/gen-json-cases-inputs.sh"
. "$SCRIPT_DIR/gen-json-cases-template.sh"
{ gen_json_cases_inputs; gen_json_cases_template; } | python3 - "$REF"
