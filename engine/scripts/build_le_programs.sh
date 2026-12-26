#!/usr/bin/env bash
# Builds LatencyEngine's own programs (exchange, traders) from the sources that a
# QuantBench build already uses. Prints the folder they are in.
#   scripts/build_le_programs.sh BUILD
set -euo pipefail
build=${1:?usage: build_le_programs.sh BUILD}
src=$(sed -n 's/^LatencyEngine_SOURCE_DIR:STATIC=//p' "$build/CMakeCache.txt")
[[ -n $src ]] || { echo "no LatencyEngine in $build/CMakeCache.txt, configure first" >&2; exit 1; }
cmake -S "$src" -B "$build/latencyengine-programs" -DLE_LIBRARY_ONLY=OFF -DBUILD_TESTING=OFF >&2
cmake --build "$build/latencyengine-programs" -j2 --target le_exchange le_loadgen le_snapshot >&2
echo "$build/latencyengine-programs"
