#!/usr/bin/env bash
# LatencyEngine's exchange with random traders, and a recorder that is killed in
# the middle with kill -9, again and again. At the end the log is compared with
# the exchange's own journal, message by message, and turned into a database day.
#
#   scripts/record_demo.sh BUILD [LE_BUILD]
#     BUILD     build folder of QuantBench, with qb_record in it
#     LE_BUILD  build folder of LatencyEngine with its programs. Made if not given
#   KILLS=5 RATE=20000 SECONDS_TO_RUN=8 DROP_A=50 DROP_B=70
set -euo pipefail

qb=${1:?usage: record_demo.sh BUILD [LE_BUILD]}
le=${2:-$("$(dirname "$0")/build_le_programs.sh" "$qb")}
kills=${KILLS:-5}
rate=${RATE:-20000}
seconds=${SECONDS_TO_RUN:-8}
for program in "$le"/apps/{le_exchange,le_loadgen,le_snapshot} "$qb/apps/qb_record"; do
    [[ -x $program ]] || { echo "missing $program, build it first" >&2; exit 1; }
done

out=$(mktemp -d)
exchange= loadgen= snapshot= recorder=
# Stop only what this script started, also after Ctrl-C or an error.
cleanup() {
    for pid in $loadgen $recorder $snapshot $exchange; do kill -INT "$pid" 2>/dev/null || true; done
    wait || true
    rm -rf "$out"
}
trap cleanup EXIT

# Random secrets for the traders, gone at exit.
umask 077
for i in 100 101 102 103; do
    echo "$i random$i $(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')"
done >"$out/accounts.txt"

start_recorder() {
    "$qb/apps/qb_record" record --log="$out/log" --status-ms=20 >"$out/recorder.$1.txt" 2>&1 &
    recorder=$!
}

start_recorder 0
"$le/apps/le_exchange" --journal="$out/day.journal" --accounts="$out/accounts.txt" \
    --drop-a="${DROP_A:-50}" --drop-b="${DROP_B:-70}" >"$out/exchange.txt" 2>&1 &
exchange=$!
for _ in $(seq 50); do
    grep -q "orders on tcp" "$out/exchange.txt" && break
    kill -0 "$exchange" 2>/dev/null || { cat "$out/exchange.txt"; exit 1; }
    sleep 0.1
done
"$le/apps/le_snapshot" >"$out/snapshot.txt" 2>&1 &
snapshot=$!
"$le/apps/le_loadgen" --rate="$rate" --seconds="$seconds" --symbols=4 --account=100 \
    --accounts="$out/accounts.txt" >"$out/loadgen.txt" 2>&1 &
loadgen=$!

echo "random traders send $rate orders/s for $seconds s; the recorder is killed $kills times"
status=0
for k in $(seq "$kills"); do
    sleep "$(awk -v s="$seconds" -v n="$kills" 'BEGIN { print s / (n + 1) }')"
    kill -KILL "$recorder"
    wait "$recorder" 2>/dev/null || true
    # What it had promised, and what is really there.
    said=$(sed -n 's/^logged up to message //p' "$out/recorder.$((k - 1)).txt" | tail -1)
    log=$(echo "$out"/log/*/)
    has=$("$qb/apps/qb_record" check --log="$log" | sed -n 's/.*last one is number \([0-9]*\).*/\1/p' || true)
    echo "kill $k: the recorder had reported $said as logged, the log holds $has"
    ((has >= said)) || { echo "LOST LOGGED MESSAGES" >&2; status=1; }
    start_recorder "$k"
done

wait "$loadgen" || status=1
loadgen=
kill -INT "$exchange"
wait "$exchange" || status=1
exchange=
wait "$recorder" || status=1  # ends by itself: the exchange said that the day is over
recorder=
grep -E "market data|retransmit:" "$out/exchange.txt"
echo
echo "--- last run of the recorder ---"
grep -v "^logged up to" "$out/recorder.$kills.txt"
echo
echo "--- the log against the exchange's own journal ---"
"$qb/apps/qb_record" check --log="$log" --journal="$out/day.journal" || status=1
echo
echo "--- end of the day ---"
"$qb/apps/qb_record" end-day --log="$log" --db="$out/db" --day="$(date -u +%F)" --delete-log=1 || status=1
echo
if ((status == 0)); then echo "no message is missing after $kills kills"
else echo "SOMETHING IS WRONG" >&2
fi
exit "$status"
