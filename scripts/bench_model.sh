#!/usr/bin/env bash
# Builds the C++ model runner, compares it with PyTorch and writes results/model-runner.json.
# Usage: scripts/bench_model.sh [--runs=5000] [--windows=10000] [--cpu=1] [--data=/data/fi2010]
# Env:   BUILD   an existing, configured Release build (default ./build)
#        PYTHON  an interpreter with torch and numpy (default python3)
# Close other programs first: a busy machine mostly shows up in p99 and p99.9.
set -euo pipefail
cd "$(dirname "$0")/.."
build=${BUILD:-build}
[[ -f $build/CMakeCache.txt ]] || cmake -S engine -B "$build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" -j2 --target qb_predict bench_model
PYTHONPATH=python "${PYTHON:-python3}" scripts/bench_model.py --build="$build" "$@"
python3 scripts/check_results.py
