#!/usr/bin/env bash
# Install a model (.nnb) into the firmware:
#   1. convert it to models/converted/wand_model_data.[ch] (bit-exact floats)
#   2. rebuild the host tools with it
#   3. regenerate the golden vectors (tests/golden) from the model itself,
#      cross-checked with the official NNabla C Runtime when NNABLART is set
#   4. run the PC tests
# Usage: scripts/update_model.sh [models/trained/model.nnb]
set -euo pipefail
source "$(dirname "$0")/env.sh"
cd "$APP_DIR"
MODEL="${1:-models/trained/model.nnb}"
python tools/convert_model.py "$MODEL" -o models/converted
cmake -S tests/host -B build/host -G Ninja >/dev/null
cmake --build build/host --target native_infer
ARGS=(--model "$MODEL" --native build/host/native_infer --write-golden tests/golden)
if [ -n "${NNABLART:-}" ]; then ARGS+=(--nnablart "$NNABLART"); fi
python tools/reference_inference.py "${ARGS[@]}" --report build/host/reference_report.json
MODEL="$MODEL" scripts/host_test.sh
