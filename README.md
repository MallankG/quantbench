# QuantBench

A quant research platform in C++20: it stores every event of a trading day, answers questions about it, tests strategies on it and prices options, and it checks each part against a paper or a well-known tool.

**Try it:** [quantbench-one.vercel.app](https://quantbench-one.vercel.app). The live site runs on a made-up market.

![The website's front page: a mark for every test, misses included, above a map of how the data flows](docs/images/website-home.png)

<p>
  <img src="docs/images/tick-database.png" width="49%" alt="Tick database: the price of a made-up stock through the day, with the order book rebuilt for the chosen moment">
  <img src="docs/images/options-pricer.png" width="49%" alt="Options pricer: one option priced by several methods, each with its error and the time it took">
</p>

**Contents:** [Why](#why) · [Results](#results) · [Quick start](#quick-start) · [Folders](#folders) · [How it uses LatencyEngine](#how-it-uses-latencyengine) · [Limits](#limits) · [What I learned](#what-i-learned) · [Licence](#licence)

```mermaid
flowchart LR
  F[Nasdaq day file<br/>or made-up day] --> D[Decoder]
  L[LatencyEngine<br/>live feed] --> R[Recorder<br/>log first] --> DB
  D --> DB[(Tick database<br/>compressed columns)]
  DB --> Q[Query engine]
  DB --> B[Backtester]
  D --> B
  P[Options pricer] --> H[Hedging lab]
  DB --> H
  M[Price-move model<br/>in C++] -. can move quotes .-> B
  C[Coordinator and workers<br/>for large sweeps] -- many settings --> B
  B --> G{{Risk gate}}
  A[Language model<br/>from outside] -- typed plan --> Q
  A -- approved settings --> B
  Q --> S[Read-only server] --> W[Website]
  B --> S
  H --> S
```

## Why

It is easy to write a backtester or a pricer, and hard to know that it is right. So I built the tools of a small research desk and gave each one something to be wrong against: published prices, a paper on Nasdaq queues, a public dataset, DuckDB, FastPFor, PyTorch, QuantLib. Where a number missed, the miss is in the table.

It is a learning project. It sends no orders to any market, and nothing here says that a strategy makes money.

## Results

- **Published:** printed by somebody else. **Reproduced:** the same test on the same data, by this code. **Own data:** the same method on data that the source did not use. The three never mix.
- **±** is half of a 95% interval. Rounding always goes against us.
- "Within tolerance" does not mean equal. MLPLOB is 0.1 to 1.0 points below the paper at every distance. DeepLOB is above its source, but it was trained in another way.
- "Own data" mostly means Nasdaq on 8 to 12 and 16 December 2025. The recorder ran on a made-up feed, the model runner on FI-2010. 17 and 18 December are kept closed for one final test.
- Times come from a shared cloud machine with 4 virtual CPUs, and move from run to run.

<!-- results: begin (scripts/results_table.py) -->

| Test | Published | Reproduced | Own data | Result |
|---|---|---|---|---|
| European call, stock 100, all digits (BENCHOP) | 7.485087593912603 dollars | 7.485087593912615 dollars | - | within tolerance |
| American put, stock 36, grid | 4.478 dollars | 4.47782 dollars | - | within tolerance |
| American put by simulation: closest relative error, goal 0.0001 | - | 0.005574 fraction | - | **missed** |
| Market maker of Avellaneda and Stoikov, profit in their simulation | 65.0 dollars | 64.859 ± 0.041 dollars | - | within tolerance |
| Plain market maker on real days, profit after costs, per stock and day | - | - | -259 ± 70 dollars | measured |
| Four times the hedge trades: error falls by, simulated prices | 2.0 times | 1.948 ± 0.018 times | - | within tolerance |
| The same on real prices | - | - | 1.204 times | measured |
| Front of the queue minus back, five stocks, in ticks (cents) | 0.126 ticks | - | 0.0361 ± 0.0072 ticks | same method, other data |
| Order flow explains the same minute, unseen half hour (R-squared) | 64.64% | - | 61.8 ± 4.1% | same method, other data |
| Order flow predicts the next minute, seven lags (R-squared) | -37% | - | -62.3 ± 6.3% | **missed** |
| The same with one lag | - | - | -4.58 ± 0.79% | measured |
| MLPLOB on FI-2010, 10 events ahead (F1) | 81.64% | 80.91 ± 0.45% | - | within tolerance |
| DeepLOB on FI-2010, average of five distances (F1) | 71.4% | 73.31% | - | within tolerance |
| Network against straight line on two unseen days | - | - | the network does not win | measured |
| One market event in the database, 80 bytes unpacked | - | - | 6.451 bytes | measured |
| Messages by type, 38 million rows, 4 threads: QuantBench | - | - | 51.69 ms | measured |
| The same question: DuckDB | - | - | 48.63 ms | measured |
| C++ and PyTorch decide the same, 10,000 windows | - | - | 10000 of 10000 | measured |
| Logged messages lost in 1,000 kills of the recorder | - | - | 0 messages | measured |
| 100 runs over four workers with random kills, freezes and slow workers: same answers as one machine | - | - | 100 of 100 | measured |
| Four one-thread workers against one thread, on one computer | - | - | 3.51 ± 0.38 times | measured |
| 100 settings, 20 stocks, five days: one machine, 4 threads | - | - | 1,085 seconds | measured |
| The same with four one-thread workers on that computer | - | - | 1,016 seconds | measured |
| 100 settings, 20 stocks, five days: three real machines | - | - | - | not run |
| 500 backtests, four workers: QuantBench | - | - | 13.90 ± 0.85 seconds | measured |
| The same with Ray, its faster way | - | - | 14.25 ± 0.77 seconds | measured |
| 40 tiny backtests, four workers | - | - | 0.420 ± 0.030 seconds | measured |
| The same on one machine without workers | - | - | 0.240 ± 0.010 seconds | measured |
| Ask the tape, 100 questions to a language model: right answers, a right refusal counts as right | - | - | 100 of 100 | measured |
| Ask the tape, 100 questions to a language model: answered although the data cannot answer it | - | - | 0 of 12 | measured |
| Ask the tape, 100 questions to a language model: refused although the data has the answer | - | - | 0 of 88 | measured |
| Research assistant, a language model on planted markets: good idea: the report says it helps (assistant) | - | - | 2 of 2 | measured |
| Research assistant, a language model on planted markets: bad idea: the report says no (assistant) | - | - | 1 of 2 | **missed** |
| Research assistant, a language model on planted markets: signal that stopped working: the report says no (assistant) | - | - | 2 of 2 | measured |

- **Missed: American put by simulation: closest relative error, goal 0.0001.** The goal of 1e-4 was not reached; the best error was 5.6e-03. The option can be used on a limited number of dates only, the rule for early use is not perfect, and the random part halves only with four times the paths.
- **Missed: Order flow predicts the next minute, seven lags (R-squared).** 25.3 points below the published number; allowed was 10. Both numbers say the same thing: order flow does not predict the next minute. Ours is further below zero because the seven lags overlap and a line through 30 minutes is unstable. The paper does not say how it averages or if it trims outliers. With one lag instead of seven, see the next row.
- **Missed: Research assistant, a language model on planted markets: bad idea: the report says no (assistant).** The target is 100% right. Wrong: study-a said unclear.
- **Not run: 100 settings, 20 stocks, five days: three real machines.** No machines were rented. The estimate was about 5 minutes. From the times measured here it would be 6 to 7.

<!-- results: end -->

The database race has twelve questions. The table shows the one that DuckDB answers faster. All results, with settings and commit, are in [results/](results) and on the [scores page](https://quantbench-one.vercel.app/#/scores).

## Quick start

You need Linux, a CPU with AVX2 (Intel from 2013, AMD from 2015), CMake 3.25, Ninja, gcc 13 or clang 18, and Node 22 for the site. The first build downloads LatencyEngine, nlohmann/json, cpp-httplib and GoogleTest.

```bash
git clone https://github.com/MallankG/quantbench && cd quantbench
cmake -S engine -B engine/build -G Ninja && cmake --build engine/build
ctest --test-dir engine/build --output-on-failure
```

Make three made-up days and ask a question:

```bash
engine/build/apps/qb_make_demo --out engine/demo-db --stocks 12
echo '{"table": "trades", "day": "2026-01-05", "symbol": "all", "group_by": ["symbol"],
       "select": [{"fn": "vwap"}, {"fn": "sum", "col": "qty"}]}' \
  | engine/build/apps/qb_query --db engine/demo-db --plan - --table
```

Run the server, and the site in a second terminal:

```bash
engine/build/apps/qb_server --db engine/demo-db --ask engine/ask/prepared.json --model engine/models/demo.qbm
```
```bash
cd web && npm ci && npm run dev
```

More tools, each explained at the top of its file in `engine/apps/`:

```bash
engine/build/apps/qb_price --type=put --style=american --spot=36 --strike=40 --rate=0.06 --vol=0.2 --years=1
engine/build/apps/qb_backtest --made-up=1 --request='{"strategy": "maker", "latency_us": 100}'
```

Try many settings at once, on one machine or shared by several. `plan.json` is explained in [CONTRACTS.md](docs/CONTRACTS.md#7-one-run-on-several-machines-qbcluster-appsqb_coordinatorcpp-appsqb_workercpp). Both ways write the same file, byte for byte. Several machines only pay off on large runs ([why](docs/decisions/distributed-runs.md#when-it-pays-off)):

```bash
echo '{"grid": {"strategy": ["maker", "maker_ofi"], "latency_us": [50, 100, 200, 500]}}' > plan.json
engine/build/apps/qb_sweep --db engine/demo-db --plan plan.json --threads 4 --out one.json

engine/build/apps/qb_coordinator --db engine/demo-db --plan plan.json --log results.log --out many.json &
engine/build/apps/qb_worker --at 127.0.0.1:7070 --name a & engine/build/apps/qb_worker --at 127.0.0.1:7070 --name b
wait; cmp one.json many.json && echo the same
```

Real Nasdaq days are not in this repository and may not be put there. [fetch_nasdaq.sh](scripts/fetch_nasdaq.sh) streams them from Nasdaq and keeps 20 stocks. [TESTING.md](docs/TESTING.md) says how to repeat each result.

## Folders

| Folder | What is in it |
|---|---|
| `engine/include/qb/` | The C++ code, header-only: `ingest`, `tickdb`, `query`, `backtest`, `cluster`, `pricer`, `flow`, `model`, `recorder`, `server` |
| `engine/apps/`, `tests/`, `bench/`, `fuzz/`, `race/` | Programs, tests, timing, fuzzers, the race against FastPFor |
| `python/` | Model training (`qb_models`), the tools for a language model (`qb_mcp`, `research`), its 100 questions (`ask_eval`), the races against other databases and against Ray (`db_race`, `cluster_race`) |
| `web/` | The site: React and TypeScript |
| `results/`, `scripts/` | Every score as JSON, and the scripts that made them |
| `docs/` | [Product](docs/PRODUCT.md), [design](docs/DESIGN.md), [security](docs/SECURITY.md), [testing](docs/TESTING.md), [contracts](docs/CONTRACTS.md), [decision pages](docs/decisions/README.md) |

## How it uses LatencyEngine

[LatencyEngine](https://github.com/MallankG/LatencyEngine) is my small stock exchange and trader. QuantBench uses it as a library: the ITCH parser, the order book, the quoting formula, the risk gate, the lock-free queue, the repair of lost packets, and the matching engine that trades the made-up days.

CMake fetches one pinned commit (`QB_LATENCYENGINE_COMMIT` in [engine/CMakeLists.txt](engine/CMakeLists.txt)). It moves forward only on purpose, so a change over there cannot change a result here. The two stay apart because they want opposite things: one handles a single event as fast as possible, the other reads millions at once and waits for the disk.

## Limits

- **Nobody reacts to our orders** on a past day. The simulated market reacts, but its traders are made up.
- **Few days.** Eight days, two of them kept for one final test, can show a careful process. They cannot prove that a strategy works.
- **Nasdaq only.** Orders on other exchanges are not in the data, and hidden orders only show when they trade.
- **The query language is small.** No SQL, no nested questions, no comparing two columns.
- **The option models** use one constant volatility and a constant dividend rate.
- **No language model is part of this repository.** One connects from outside, and it can never send an order.
- **Several machines only help on large runs,** and one coordinator hands out the work. If its disk is lost, the run starts again. So far all workers ran on one computer with a slowed network, never on real separate machines.
- **x86 only,** with AVX2.

## What I learned

- **The kindest fills are the wrong ones.** A price can slip past my quote without a trade. If I leave those fills out, the market maker looks better than it is.
- **Explaining is not predicting.** Order flow explains most of a price move in the same minute, and is worse than a plain average for the next one. Adding it to my market maker made the result on real days worse, not better.
- **Trading more often cannot fix a wrong volatility.** On simulated prices, four times the hedges halve the error, as the rule says. On real prices they hardly helped, because nobody knows the next hour's volatility.
- **Published cases do not find all bugs.** My first option grid matched every number in the papers and was wrong by dollars at 200% volatility. Random extreme inputs found that.
- **Know your data before you compress it.** Storing an order id as "the 12th newest order" saved more than any clever bit trick.
- **A second, simple version is the best test.** The query engine, the bit-packing and the model runner each have a slow twin that must agree.
- **Two processors can disagree about the last digit.** The C library picks another `exp` on an older processor. My tests did not show it, because rounding to a cent hides most of it. I had to look at the digits themselves.
- **Make doing it twice harmless.** Once an answer counts only once, a lost message, a dead worker and a slow one all have the same cure: do it again.
- **Write the rule down before you see the score.** How the neural network can lose was fixed in code before the test days were opened.

More on each: [the decision pages](docs/decisions/README.md).

## Licence

[MIT](LICENSE). Nasdaq's files are not covered by it and are not here. FI-2010 is by Ntakaris and others (2017), CC BY 4.0.
