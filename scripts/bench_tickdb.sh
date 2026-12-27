#!/usr/bin/env bash
# Measures the tick database and writes results/compression.json and
# results/database-io.json. Run it on a quiet machine: everything is timed.
#   scripts/bench_tickdb.sh DB CUTS_DIR [DAY]
# DB: a database made by qb_ingest. CUTS_DIR: the raw day files, DAY.itch.
# Needs python3 with the `zstandard` package. FastPFor is downloaded, unless
# QB_FASTPFOR_DIR names a local copy. CMAKE_ARGS is passed on to cmake.
set -euo pipefail
db=$1; cuts=$2; day=${3:-2025-12-09}
here=$(cd "$(dirname "$0")/.." && pwd)
build=${BUILD_DIR:-$here/engine/build-bench}
work=$(mktemp -d)
plain="$db/.bench-plain.qbt"  # next to the database, to measure the same disk
trap 'rm -rf "$work" "$plain"' EXIT

# shellcheck disable=SC2086
cmake -S "$here/engine" -B "$build" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DQB_RACE=ON \
  -DQB_FASTPFOR_DIR="${QB_FASTPFOR_DIR:-}" ${CMAKE_ARGS:-} > /dev/null
cmake --build "$build" -j2 --target bench_tickdb bench_tickdb_io race_fastpfor

pin="taskset -c 2"  # one core for the single-threaded races
$pin "$build/bench/bench_tickdb" "$db" "$day" "$cuts/$day.itch" "$plain" "$work/1.json"
$pin "$build/race/race_fastpfor" "$db" "$day" "$work/2.json"
$pin python3 "$here/scripts/bench_tickdb_zstd.py" "$cuts/$day.itch" "$db/$day" "$plain" "$work/1.json" "$work/3.json"
$pin "$build/bench/bench_tickdb_io" "$db" "$day" "$work/io.json"

mkdir -p "$here/results"
python3 - "$here/results" "$work" <<'PY'
import json, pathlib, sys
results, work = map(pathlib.Path, sys.argv[1:])
parts = [json.loads((work / f"{n}.json").read_text()) for n in (1, 2, 3)]
(results / "compression.json").write_text(json.dumps(sum(parts, []), indent=1) + "\n")
(results / "database-io.json").write_text((work / "io.json").read_text())
PY
python3 "$here/scripts/check_results.py"
