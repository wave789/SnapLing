#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ -d .deps/usr ]]; then source tools/dev-env.sh; fi
run_tests=true
cmake_args=()
for arg in "$@"; do
    case "$arg" in
        --no-tests) run_tests=false ;;
        *) cmake_args+=("$arg") ;;
    esac
done
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "${cmake_args[@]}"
if "$run_tests"; then
    cmake --build build --parallel "${SNAPLING_JOBS:-4}"
else
    cmake --build build --target snapling --parallel "${SNAPLING_JOBS:-4}"
fi
if [[ "${SNAPLING_SKIP_OCR_RUNTIME:-0}" != 1 ]]; then
    python3 tools/prepare-paddleocr-runtime.py --output build/paddleocr-runtime
fi
if "$run_tests"; then
    ctest --test-dir build --output-on-failure
fi
