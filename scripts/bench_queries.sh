#!/bin/bash
# The database race: QuantBench, DuckDB and Polars on one real day.
#   scripts/bench_queries.sh DATABASE [DAY]
# Needs an engine build in engine/build (or $BUILD) and: pip install duckdb polars pyarrow
set -euo pipefail
cd "$(dirname "$0")/.."
db=${1:?which database?} day=${2:-2025-12-08}
build=${BUILD:-engine/build}
cmake --build "$build" -j2 --target qb_query qb_export bench_query
work=$(mktemp -d /tmp/qb-race.XXXXXX)
trap 'rm -rf "$work"' EXIT
PYTHONPATH=python python3 -m db_race.race --build "$build" --db "$db" --day "$day" --work "$work"
python3 scripts/check_results.py
