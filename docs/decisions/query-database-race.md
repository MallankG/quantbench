# Database race: how to compare fairly, and what we do not claim

## Problem

"My database is fast" means nothing without a comparison, and a comparison is easy to get wrong, also by accident.

## Choice

Twelve questions on one real day (8 December 2025, 20 stocks, 38 million events), asked to QuantBench, [DuckDB](https://duckdb.org) and [Polars](https://pola.rs). The questions are in [queries.py](../../python/db_race/queries.py), each written for all three.

Seven of them (q01 to q07) follow queries of [KX's NYSE TAQ benchmark](https://kx.com/blog/the-kx-nyse-taq-benchmark/), as KX describes them on its blog, in our own words. Each names the one it follows. We could not open KX's repository from our machine, so nothing was copied from it. The other five are common questions of the same kind.

## Rules

1. **Equal answers first.** Every cell of every answer is compared. One difference, and no time is written.
2. **Same rows, same order on disk**, by stock and then by time. DuckDB and Parquet can skip blocks as we do.
3. **The others get what suits them**: small number types, NULL for missing prices, ENUM for the stock, DuckDB's own tables as well as Parquet, DuckDB's ASOF join, and for Polars the faster of its two engines, per question.
4. **Same threads** (1 and 4), warm, median of nine runs after one that does not count. A run lasts from the question to the complete answer in memory. For us that includes reading the JSON plan.
5. All settings and versions stand next to each number in `results/database.json`.

## Where the others are better

- **Wide, simple scans** (q11, messages by type): DuckDB beats us, more clearly with four threads. A likely reason, which we did not prove: it keeps the type in 8 bits, so one instruction handles many, while we widen every number to 64 bits.
- **Anything we did not build.** They answer all of SQL, sort and join freely, and handle data that does not fit in memory. We answer one kind of plan about three fixed tables.

## Why we win where we do

- **The data is in the order of the questions.** For the as-of join (q04, q05) and the time-weighted average (q09) we walk forward through sorted rows. A general database sorts or hashes first, because it cannot know.
- **No planning, and few layers.** On questions of a millisecond (q01, q12), that is most of the time of the others.

So this race shows what a special-purpose design is worth. It does not show that our code is better than theirs.

## What we do not claim

- No comparison with KX's published times. Their machine, data and queries are different.
- Not the original test: NYSE's file server could not be reached from here, so the sample day of that benchmark is marked `not_run`.
- One day and one machine, a shared cloud computer.

## How to run it

`scripts/bench_queries.sh /path/to/database 2025-12-08`, after `pip install duckdb polars pyarrow`. It needs about 1.5 GB in `/tmp` and removes it afterwards.
