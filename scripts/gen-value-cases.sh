#!/bin/sh
# Regenerates src/value/corpus_tests.blood from the reference jq 1.8.2 binary.
# The generated test file is committed; `blood test` never invokes the reference.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
REF="$ROOT/.ref/jq-1.8.2"
[ -x "$REF" ] || { echo "missing reference binary: $REF" >&2; exit 1; }
cd "$ROOT"
. "$SCRIPT_DIR/gen-value-cases-inputs.sh"
. "$SCRIPT_DIR/gen-value-cases-template.sh"
{ gen_value_cases_inputs; gen_value_cases_template; } | python3 - "$REF"
