#!/bin/bash
# FI-2010: unpack, train (goes on where it stopped), score the full test set, write
# results/fi-2010.json and export engine/models/fi2010.qbm.
# usage: scripts/train_fi2010.sh [model:horizon[:start from this horizon] ...]
#   ZIPS   folder with the four zip files of https://github.com/LeonardoBerti00/TLOB (data/FI_2010)
#   DATA   where to unpack them    (default /data/fi2010)
#   OUT    folder for the models   (default /data/models/fi2010)
#   PYTHON the interpreter (default python3), THREADS (default 3)
# Data: Ntakaris et al. (2017), CC BY 4.0. It is not in this repository.
set -euo pipefail
cd "$(dirname "$0")/.."
data=${DATA:-/data/fi2010} out=${OUT:-/data/models/fi2010} python=${PYTHON:-python3}
export PYTHONPATH=python OMP_WAIT_POLICY=PASSIVE
runs=("$@")
[[ ${#runs[@]} -gt 0 ]] || runs=(mlplob-small:10 logistic:{10,20,30,50,100} mlplob:10 mlplob:{100,50,20,30}:10 deeplob:100 deeplob:{10,50,20,30}:100)
mkdir -p "$data"
for part in Train_Dst_NoAuction_ZScore_CF_7 Test_Dst_NoAuction_ZScore_CF_{7,8,9}; do
  [[ -s $data/$part.txt || -s $data/test.npy ]] || unzip -oq "${ZIPS:?name the folder with the zip files}/$part.zip" -d "$data"
done
"$python" -m qb_models.fi2010 --data "$data" --out "$out" --threads "${THREADS:-3}" "${runs[@]}"
"$python" -m qb_models.fi2010_results --data "$data" --out "$out"
"$python" -m qb_models.export --run "$out/mlplob-small-h10" --data "$data" --out engine/models
