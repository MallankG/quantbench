#!/bin/bash
# Prices the published options, times every method, and writes results/option-*.json
# and results/curves/pricer-speed.json. Takes about five minutes. Run it on a quiet machine.
# Other arguments go to cmake.
set -euo pipefail
cd "$(dirname "$0")/.."
build=${BUILD:-engine/build}
cmake -S engine -B "$build" -DCMAKE_BUILD_TYPE=Release "$@" >/dev/null
cmake --build "$build" -j2 --target bench_pricer
"$build/bench/bench_pricer" results
python3 scripts/check_results.py
