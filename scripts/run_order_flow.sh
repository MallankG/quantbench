#!/bin/bash
# Order flow study: raw days -> ten-second bars -> results/order-flow.json.
# usage: scripts/run_order_flow.sh [--final] [day ...]
#   CUTS   folder with YYYY-MM-DD.itch files (default /data/cuts)
#   WORK   folder for the tables in between   (default /data/order-flow)
#   BUILD  the build folder                   (default ./build)
#   PYTHON the interpreter                    (default python3)
# Without --final the programs refuse to open the test days, 17 and 18 December.
set -euo pipefail
cd "$(dirname "$0")/.."
final=()
if [[ ${1:-} == --final ]]; then final=(--final); shift; fi
days=("$@")
[[ ${#days[@]} -gt 0 ]] || days=(2025-12-08 2025-12-09 2025-12-10 2025-12-11 2025-12-12 2025-12-16)
cuts=${CUTS:-/data/cuts} work=${WORK:-/data/order-flow} build=${BUILD:-build}
mkdir -p "$work"
tables=()
for day in "${days[@]}"; do
  table=$work/$day.csv
  if [[ ! -s $table || $build/apps/qb_flow -nt $table ]]; then
    "$build/apps/qb_flow" "$cuts/$day.itch" --from=09:30 --to=15:30 --seconds=10 "${final[@]}" > "$table.part"
    mv "$table.part" "$table"
  fi
  tables+=("$table")
done
PYTHONPATH=python "${PYTHON:-python3}" -m qb_models.order_flow "${tables[@]}"
