#!/usr/bin/env bash
# Compiles BubbleGun2 to WebAssembly, into ../src/wasm. Needs Emscripten in the
# PATH (source emsdk_env.sh) and CMake.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"
if ! command -v emcmake > /dev/null; then
    echo "Emscripten was not found. Install it from https://github.com/emscripten-core/emsdk and source emsdk_env.sh." >&2
    exit 1
fi

emcmake cmake -S . -B build -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build build --parallel 4
mkdir -p ../src/wasm
cp build/bubblegun.js build/bubblegun.wasm ../src/wasm/
ls -l ../src/wasm
