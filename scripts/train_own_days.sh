#!/bin/bash
# Price-move models on our own days.
# usage: scripts/train_own_days.sh           train on 8 to 12 December, choose on 16, freeze
#        scripts/train_own_days.sh --final   score 17 and 18 December, ONCE (a second time needs --again='why')
#        scripts/train_own_days.sh --demo    the small public model, from made-up days only
#   CUTS   folder with YYYY-MM-DD.itch files (default /data/cuts)
#   WORK   folder for the rows               (default /data/own-days/rows)
#   OUT    folder for models and choices     (default /data/models/own-days)
#   BUILD  the build folder (default ./build), PYTHON the interpreter (default python3)
set -euo pipefail
cd "$(dirname "$0")/.."
cuts=${CUTS:-/data/cuts} work=${WORK:-/data/own-days/rows} out=${OUT:-/data/models/own-days}
build=${BUILD:-build} stocks=${STOCKS:-CSCO,INTC,BAC,PFE,MSFT}
py=("${PYTHON:-python3}" -m qb_models.own_days)
export PYTHONPATH=python OMP_WAIT_POLICY=PASSIVE

rows() {  # day [--final]
  if [[ ! -d $work/$1 || $build/apps/qb_dataset -nt $work/$1 ]]; then
    rm -rf "${work:?}/$1" "$work/$1.part"
    "$build/apps/qb_dataset" "$cuts/$1.itch" --out="$work/$1.part" --symbols="$stocks" "${@:2}"
    mv "$work/$1.part" "$work/$1"
  fi
}

case ${1:-} in
  "")
    for d in 08 09 10 11 12 16; do rows "2025-12-$d"; done
    "${py[@]}" tune --data="$work" --out="$out" --stocks="$stocks" ;;
  --final)
    [[ -s $out/frozen.json ]] || { echo "nothing is frozen yet: run without --final first" >&2; exit 1; }
    for d in 17 18; do
      [[ -s $cuts/2025-12-$d.itch ]] || { echo "2025-12-$d is not here yet" >&2; exit 1; }
    done
    "${py[@]}" final --claim --out="$out" "${@:2}"  # from here on the test days count as used
    for d in 17 18; do rows "2025-12-$d" --final; done
    "${py[@]}" final --data="$work" --out="$out" ;;
  --demo)
    made_up=${WORK:-/data/own-days/made-up}
    rm -rf "$made_up"
    for seed in $(seq 1001 1016); do
      "$build/apps/qb_dataset" "demo:$seed:30" --out="$made_up/seed-$seed" --from=09:30 > /dev/null
    done
    rm -rf "$out/demo"
    "${py[@]}" demo --data="$made_up" --out="$out" ;;
  *) echo "unknown option $1" >&2; exit 2 ;;
esac
