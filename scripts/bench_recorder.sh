#!/usr/bin/env bash
# Measures the recorder and writes results/recorder.json:
#   1. kill -9 at random moments, speed and delay  (engine/bench/bench_recorder.cpp)
#   2. LatencyEngine's exchange with and without a recorder listening, in turns
#
#   scripts/bench_recorder.sh BUILD [LE_BUILD]
#   KILLS=1000 PAIRS=10 RATE=20000
# Needs four CPUs with nothing else to do. Otherwise the times mean little.
set -euo pipefail
cd "$(dirname "$0")/.."

qb=${1:?usage: bench_recorder.sh BUILD [LE_BUILD]}
kills=${KILLS:-1000}
pairs=${PAIRS:-10}
rate=${RATE:-20000}
cmake --build "$qb" -j2 --target bench_recorder qb_record >&2
le=${2:-$(engine/scripts/build_le_programs.sh "$qb")}

out=$(mktemp -d)
exchange= recorder=
cleanup() {
    for pid in $recorder $exchange; do kill -INT "$pid" 2>/dev/null || true; done
    wait || true
    rm -rf "$out"
}
trap cleanup EXIT

load=$(cut -d' ' -f1 /proc/loadavg)
"$qb/bench/bench_recorder" "$kills" | tee "$out/bench.txt"

# The same 4 seconds of random orders, once with a recorder and once without.
# Who goes first changes every time, so a slow drift of the machine hits both.
one_run() {  # with|without, number
    if [[ $1 == with ]]; then
        "$qb/apps/qb_record" record --log="$out/log" --status-ms=0 --snapshot= \
            >"$out/recorder.$2.txt" 2>&1 &
        recorder=$!
        sleep 0.2
    fi
    "$le/apps/le_exchange" >"$out/exchange.$1.$2.txt" 2>&1 &
    exchange=$!
    for _ in $(seq 50); do
        grep -q "orders on tcp" "$out/exchange.$1.$2.txt" && break
        sleep 0.1
    done
    "$le/apps/le_loadgen" --rate="$rate" --seconds=4 --symbols=4 >"$out/loadgen.$1.$2.txt"
    kill -INT "$exchange"
    wait "$exchange"
    exchange=
    if [[ $1 == with ]]; then
        wait "$recorder" || { cat "$out/recorder.$2.txt" >&2; exit 1; }
        recorder=
        rm -rf "$out/log"
    fi
}
for i in $(seq "$pairs"); do
    if ((i % 2)); then one_run with "$i"; one_run without "$i"
    else one_run without "$i"; one_run with "$i"
    fi
done

mkdir -p results
python3 - "$out" "$pairs" "$rate" "$load" <<'PYTHON'
import datetime, json, pathlib, re, statistics, subprocess, sys

out, pairs, rate, load = pathlib.Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
bench = dict(re.findall(r"^(\w+) ([\d.]+)$", (out / "bench.txt").read_text(), re.M))
bench = {k: float(v) for k, v in bench.items()}
commit = subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], capture_output=True, text=True, check=True)

def run(settings):
    return {"machine": "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux",
            "data": "Made-up orders on the machine's own network", "code": commit.stdout.strip(),
            "settings": f"{settings}; load average before: {load}", "date": str(datetime.date.today())}

def result(id, name, metric, unit, better, value, error, note, settings, ok=True, why=""):
    return {"id": id, "suite": "recorder", "name": name, "metric": metric, "unit": unit, "better": better,
            "published": None, "reproduced": None, "own": {"value": value, "error": error, "note": note},
            "status": "done" if ok else "missed", "why": why, "run": run(settings)}

def row(file, label):  # p50 and p99 of a line in LatencyEngine's latency table
    line = next(l for l in file.read_text().splitlines() if l.startswith(label))
    numbers = line[len(label):].split()
    return {"p50": float(numbers[1]), "p99": float(numbers[3])}

T95 = {2: 12.71, 3: 4.30, 4: 3.18, 5: 2.78, 6: 2.57, 7: 2.45, 8: 2.36, 9: 2.31, 10: 2.26, 12: 2.20, 15: 2.14, 20: 2.09}
def added(kind, label, q):  # mean of the differences between the two runs of each pair
    a, b = ([row(out / f"{kind}.{w}.{i}.txt", label)[q] for i in range(1, pairs + 1)] for w in ("with", "without"))
    d = [x - y for x, y in zip(a, b)]
    t = T95.get(pairs, 1.96 if pairs > 20 else 2.26)
    half = t * statistics.stdev(d) / pairs ** 0.5 if pairs > 1 else None
    print(f"{kind} {q}: with {statistics.median(a):.0f}, without {statistics.median(b):.0f}, added {statistics.mean(d):.0f} +- {half or 0:.0f} ns")
    return statistics.mean(d), half, statistics.median(a), statistics.median(b)

crowded = float(load) > 1.5
busy = " Preliminary: other programs kept the machine busy." if crowded else ""
kills, lost = int(bench["kills"]), int(bench["lost"])
whole = bench["complete"] == 1
limit = ("At the next rate the sender could not keep up; the recorder still did." if bench["sender_was_slow"]
         else "At the next rate some messages had to be fetched again.")
live = "sender, recorder and disk on one machine, 2 feeds, 32 messages a packet, flush every 10 ms"
results = [
    result("recorder-kills", "Times the recorder was killed with kill -9", "kills", "kills", "higher", kills, None,
           "At random moments while a feed was running that lost one packet in ten on each side.", f"{kills // 50} days, 50 kills each"),
    result("recorder-lost", "Logged messages lost after those kills", "messages lost", "messages", "lower", lost, None,
           f"Reported as logged, but missing or wrong in the log. {int(bench['sent']):,} messages were sent, and at the end every log "
           + ("held each of them once, in order." if whole else "SHOULD have held each of them, but did not."),
           f"{kills // 50} days, 50 kills each", lost == 0 and whole, "" if lost == 0 and whole else "see bench_recorder"),
    result("recorder-throughput", "Messages per second, recorded without falling behind", "throughput", "messages per second",
           "higher", bench["sustained"], None, "Highest tested rate at which three runs in a row fetched nothing again. " + limit + busy, live),
    result("recorder-log-alone", "Messages per second, writing the log only", "throughput", "messages per second", "higher",
           bench["write"], None, "One thread, no network, a flush for every 100,000 messages. Middle of 5 runs." + busy, "2,000,000 messages a run"),
    result("recorder-restart", "Messages per second, reading the log after a crash", "throughput", "messages per second", "higher",
           bench["read"], None, "Every checksum is checked. The log was still in memory. Middle of 5 runs." + busy, "2,000,000 messages a run"),
]
for q, words in (("p50", "half of the packets"), ("p99", "99 of 100 packets")):
    results.append(result(f"recorder-queue-{q}", f"Packet read until all of it is in the queue, {q}", "delay", "ns", "lower",
                          bench[q], None, f"At most this long for {words}." + busy, "100,000 messages per second; " + live))
for q in ("p50", "p99"):
    d, half, a, b = added("loadgen", "order sent -> reply received", q)
    results.append(result(f"recorder-exchange-{q}", f"Delay added to the exchange's answers, {q}", "added delay", "ns", "lower",
                          round(d), half and round(half), f"Order sent until reply received: {a:.0f} ns with a recorder, {b:.0f} ns without "
                          "(middle of all runs). On one machine the exchange itself copies each packet to one more listener, "
                          "and both share the CPU. On a real network the switch does the copying.",
                          f"{pairs} pairs of 4 seconds, {rate:,} orders per second"))
    if crowded:  # the exchange, the traders and the recorder want a CPU each, so this would only be noise
        results[-1] |= {"own": None, "status": "not_run",
                        "why": f"Other programs kept the machine busy (load {load}), so an answer took {b / 1e6:.0f} ms even "
                               "without a recorder. Only a quiet machine can show the difference."}
added("exchange", "command -> all events queued", "p50")
added("exchange", "command -> all events queued", "p99")
pathlib.Path("results/recorder.json").write_text(json.dumps(results, indent=2) + "\n")
PYTHON
python3 scripts/check_results.py
