#!/bin/bash
# Times the backtester and writes results/backtester.json. Needs a quiet machine.
#   scripts/run_backtest_bench.sh [day.itch]     without a file: a made-up day
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${QB_BUILD:-$root/engine/build}
mkdir -p "$root/results"
"$bin/bench/bench_backtest" --out="$root/results" "$@"
python3 "$root/scripts/check_results.py"
