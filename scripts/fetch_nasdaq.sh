#!/usr/bin/env bash
# Streams Nasdaq's public ITCH sample days through le_itch_cut and keeps about
# 20 stocks. The full files (about 88 GB) never sit on the disk.
# Nasdaq's files may not be republished: keep the output out of git.
#   scripts/fetch_nasdaq.sh OUT_DIR LE_BIN_DIR [YYYY-MM-DD ...]
set -euo pipefail
out=$1; bin=$2; shift 2
here=$(cd "$(dirname "$0")" && pwd)
base="https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH"
stocks=${STOCKS:-BAC,CSCO,F,INTC,PFE,AAPL,MSFT,NVDA,AMZN,TSLA,AMD,GOOGL,META,JPM,XOM,KO,T,WMT,MU,VZ}
days=("$@")
[ ${#days[@]} -gt 0 ] || days=(2025-12-08 2025-12-09 2025-12-10 2025-12-11 2025-12-12 2025-12-16 2025-12-17 2025-12-18)
for d in "${days[@]}"; do
  [ -s "$out/$d.itch" ] && { echo "$d: already here"; continue; }
  IFS=- read -r y m dd <<<"$d"
  python3 "$here/stream_url.py" "$base/S$m$dd${y:2}-v50.txt.gz" --sha-out "$out/$d.sha256" \
    | gunzip -c | "$bin/le_itch_cut" --stocks="$stocks" --until=24 --out="$out/$d.part"
  mv "$out/$d.part" "$out/$d.itch"
  "$bin/le_itch_replay" --file="$out/$d.itch" | tee "$out/$d.replay.txt"
done
