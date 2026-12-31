# Testing

Three questions, three kinds of proof. Is the code right? The tests say so. Are the numbers right? The scripts repeat them. Can it be broken? The fuzzers and the checkers try.

## What is tested, and how

| Kind | What it does |
|---|---|
| **Known answers** | Published option prices, days written by hand on which every fill can be worked out on paper, the example in the paper on the deflated Sharpe ratio |
| **A slow twin** | The query engine against a row-by-row version on 3,000 random plans. SIMD bit-packing against a plain loop, byte for byte. The model runner against a simple network and against PyTorch. The queue rule against a version where our order really stands in a list |
| **Rules that must always hold** | Put-call parity. The strict fill rule never fills more than the queue rule for the same order. Simulation errors that are as large as they claim, over 400 seeds |
| **No look into the future** | Everything after a moment is replaced by another market. All earlier decisions and fills must stay the same |
| **Same result every time** | Fixed seeds, and a fingerprint over each run. Any number of threads gives the same bits |
| **Broken input** | Damaged blocks, plans, model files and logs. A log cut off at every byte of its last records |
| **Crashes** | A database writer killed at 56 chosen moments, a recorder killed 120 times. Nothing that was finished or logged may be lost |
| **Machines that fail** | The rules of the coordinator are played through with made-up clocks, lost messages and dead workers, thousands of times in a second. Then the real programs are killed, frozen and slowed down at random. The final file must have the same bytes as that of one machine |
| **The real server** | It starts on a real port with a small database, gets bodies that are too long, and 8 visitors at once |
| **The website** | Unit tests, then a real browser on a large and on small screens, with an accessibility check and no error allowed in the console |

## Run the tests

All commands start in the root of the repository.

**C++.** Each file in `engine/tests/` is its own program, so one part can be built and run alone.

```bash
cmake -S engine -B engine/build -G Ninja -DQB_WERROR=ON && cmake --build engine/build
ctest --test-dir engine/build --output-on-failure
engine/build/tests/test_query_engine          # one program alone
```

**With the memory checkers** (address and undefined behaviour):

```bash
cmake -S engine -B engine/build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DQB_SANITIZE=address,undefined
cmake --build engine/build-asan && UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir engine/build-asan --output-on-failure
```

**With the thread checker,** only the tests that use threads:

```bash
cmake -S engine -B engine/build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DQB_SANITIZE=thread
tests="test_query_engine test_server_http test_tickdb_database test_recorder_live test_recorder_day test_backtest_run test_cluster_run"
cmake --build engine/build-tsan --target $tests && for t in $tests; do engine/build-tsan/tests/$t || break; done
```

**Fuzzers** need clang. Each runs until you stop it or the time is over:

```bash
CXX=clang++ cmake -S engine -B engine/build-fuzz -G Ninja -DQB_FUZZ=ON -DBUILD_TESTING=OFF
cmake --build engine/build-fuzz --target fuzz_block fuzz_plan fuzz_qbm fuzz_recorder_log
engine/build-fuzz/fuzz_plan -max_total_time=60
```

**Python.** Some tests call the C++ programs `qb_query`, `qb_make_demo` and `qb_dataset` in `engine/build`. Without them they are skipped, and the output says so. One test trains a small network to a fixed score. PyTorch's last digits depend on the number of threads, so use one.

```bash
python3 -m pip install --extra-index-url https://download.pytorch.org/whl/cpu -r python/requirements.txt -r python/requirements-ai.txt
QB_BUILD=$PWD/engine/build OMP_NUM_THREADS=1 python3 -m pytest python/tests -ra
```

**Website.** The browser tests use a stand-in for the C++ server.

```bash
cd web && npm ci && npx tsc --noEmit && npm test && npm run check-results
npx playwright install chromium && npm run e2e
```

**The recorder against the real exchange,** killed again and again with `kill -9`:

```bash
engine/scripts/record_demo.sh engine/build
```

The [CI](../.github/workflows/ci.yml) runs the C++ tests with gcc, clang and all three checkers, the Python tests, the website and the check of the results. It does not run the fuzzers, the timings or anything that needs real market data. It builds for AVX2, so the AVX-512 code of the model runner is tested only by a normal build on a CPU that has it.

## Repeat the results

Every number on the site and in the README comes from `results/*.json`, and each file is written by a script. It notes the machine, the data, the settings and the commit.

| Result file | Script | Needs |
|---|---|---|
| `option-prices`, `option-speed` | `scripts/bench_pricer.sh` | Nothing |
| `queue-position`, `market-maker`, `hedging` | `scripts/run_backtest_results.sh DAY.itch ...` | Nasdaq days |
| `backtester` | `scripts/run_backtest_bench.sh DAY.itch` | A Nasdaq day |
| `order-flow` | `scripts/run_order_flow.sh` | Nasdaq days |
| `compression`, `database-io` | `scripts/bench_tickdb.sh DB CUTS_DIR` | A Nasdaq day, `pip install zstandard` |
| `database` | `scripts/bench_queries.sh DB 2025-12-08` | A Nasdaq day, `pip install duckdb polars pyarrow` |
| `fi-2010` | `scripts/train_fi2010.sh` | The FI-2010 files, PyTorch. Slow without a GPU |
| `own-days` | `scripts/train_own_days.sh`, then once `--final` | Nasdaq days, PyTorch |
| `model-runner` | `scripts/bench_model.sh` | PyTorch, FI-2010 |
| `recorder` | `scripts/bench_recorder.sh BUILD` | Nothing |
| `distributed` | `scripts/bench_cluster.sh DB` | Nasdaq days of 8 to 12 December 2025, root for the slow network, `pip install -r python/cluster_race/requirements.txt` |
| `ask-the-tape` | [ask_eval/RUN.md](../python/ask_eval/RUN.md) | A language model from outside |
| `research-assistant` | [research/RUN.md](../python/research/RUN.md) | A language model from outside. The grid search needs none |

Nasdaq days come from `scripts/fetch_nasdaq.sh OUT_DIR LE_BIN_DIR`, and `qb_ingest` makes a database of them. Keep them out of the repository. Run timings on a quiet machine: the scripts for the recorder and the model runner write the load of the machine next to the numbers.

The scripts look for a finished build in different places. `BUILD=$PWD/engine/build` (`QB_BUILD=` for the two `run_backtest` scripts) names it for all but `bench_tickdb.sh`, which makes its own, and `bench_recorder.sh`, which takes it as an argument.

`scripts/record_cluster.py` records the run with a dying worker that the website plays. It needs no market data.

Then three checks:

```bash
python3 scripts/check_results.py           # every file follows the rules in CONTRACTS.md
python3 scripts/results_table.py           # writes the table in the README
cd web && npm run sync-results             # copies the results into the website
```

`scripts/check_quantlib.py` compares 200 random options with QuantLib (`pip install QuantLib`).

## Rules for a new test

- It must fail if the code is wrong. Break the code once on purpose and see it fail.
- Random input has a fixed seed, so that a failure can be repeated.
- No real market data in a test, not even one row.
- A fixed bug comes with the test that would have found it.
