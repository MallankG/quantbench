#!/usr/bin/env bash
# Measures runs over several workers and writes results/distributed.json:
#   1. a hundred runs with random failures   (engine/bench/bench_cluster_chaos.cpp)
#   2. speed, and the race against Ray       (python/cluster_race/race.py)
#
#   scripts/bench_cluster.sh DB
# DB: database with the Nasdaq days of 8 to 12 December 2025, outside of the repository.
#   ROUNDS=100 RUNS=5 PYTHON=python3
# Needs root for the slowed network, and four CPUs with nothing else to do.
set -euo pipefail
cd "$(dirname "$0")/.."

db=$(realpath "${1:?usage: bench_cluster.sh DB}")
build=${BUILD:-$PWD/engine/build}
python=${PYTHON:-python3}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cmake --build "$build" -j2 --target qb_coordinator qb_worker qb_sweep qb_job qb_make_demo bench_cluster_chaos slow_net >&2

"$build/apps/qb_make_demo" --out "$out/demo" --stocks 3 --days 1 >&2
"$build/bench/bench_cluster_chaos" --apps "$build/apps" --rounds "${ROUNDS:-100}" --out "$out/chaos.json"
cd python
"$python" -m cluster_race.race --build "$build" --db "$db" --made-up "$out/demo" --runs "${RUNS:-5}" --raw "$out/race.json"
"$python" -m cluster_race.report "$out/race.json" "$out/chaos.json"
cd ..
python3 scripts/check_results.py
