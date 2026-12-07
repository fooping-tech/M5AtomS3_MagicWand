#!/usr/bin/env bash
# PC-side tests: Python tool tests, C golden tests, 3-way inference comparison.
# Optional: NNABLART=/path/to/nnablart (built from sony/nnabla-c-runtime) adds
# the official C runtime to the comparison.
set -euo pipefail
source "$(dirname "$0")/env.sh"
cd "$APP_DIR"
python -m pytest -q tests/python
cmake -S tests/host -B build/host -G Ninja >/dev/null
cmake --build build/host
ctest --test-dir build/host --output-on-failure
ARGS=(--model "${MODEL:-models/trained/model.nnb}" --native build/host/native_infer)
if [ -n "${NNABLART:-}" ]; then ARGS+=(--nnablart "$NNABLART"); fi
python tools/reference_inference.py "${ARGS[@]}" --report build/host/reference_report.json
