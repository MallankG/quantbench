#!/bin/bash
# Runs every backtester study again and writes results/{queue-position,market-maker,hedging}.json
# and results/curves/*. Results of the same code and data are always the same.
#   scripts/run_backtest_results.sh /data/cuts/2025-12-08.itch /data/cuts/2025-12-09.itch ...
# Give it exactly the days that should count. It never adds days by itself. The test
# days, 17 and 18 December, open only with --final=yes as the first word.
set -euo pipefail
[ $# -gt 0 ] || { echo "name the day files" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${QB_BUILD:-$root/engine/build}
mkdir -p "$root/results/curves"
"$bin/apps/qb_queue_study" --out="$root/results" "$@"
"$bin/apps/qb_market_maker_sim" --out="$root/results" "$@"
"$bin/apps/qb_hedge" --out="$root/results" "$@"
python3 "$root/scripts/check_results.py"
