"""Twelve questions, each written for three engines.

They follow KX's NYSE TAQ benchmark (https://kx.com/blog/the-kx-nyse-taq-benchmark/)
in our own words. `follows` names the query of theirs that it is modelled on, as
far as KX describes it on its blog. The others are common questions of the same
kind. Nothing here was copied from their repository, and our data, tables and
wording differ, so the times cannot be compared with KX's.

Rules for all three versions:
- Same rows, same order of the answer. race.py compares every cell first.
- Prices are whole numbers of 1/10000 dollar in all engines, and become dollars
  at the end. Missing prices are NULL for the others.
- Each engine gets what its own manual recommends: DuckDB its ASOF join, Polars
  lazy expressions and join_asof.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

import polars as pl

SECOND = 1_000_000_000
OPEN, CLOSE = (9 * 60 + 30) * 60 * SECOND, 16 * 3600 * SECOND


def at(text: str) -> int:
    h, m, s = ([int(x) for x in text.split(":")] + [0])[:3]
    return ((h * 60 + m) * 60 + s) * SECOND


@dataclass
class Query:
    id: str
    title: str
    follows: str
    plan: dict                    # QuantBench; race.py adds the day and the limit
    sql: str                      # DuckDB
    lazy: Callable                # Polars: f(trades, quotes, events) -> LazyFrame


def between(col: str, start: int, end: int):
    return (pl.col(col) >= start) & (pl.col(col) < end)


def dollars(e: pl.Expr) -> pl.Expr:
    return e / 10_000


def asof(trades: pl.LazyFrame, quotes: pl.LazyFrame) -> pl.LazyFrame:
    return trades.join_asof(quotes.select("symbol", "seq", "bid", "ask"), on="seq", by="symbol",
                            strategy="backward", allow_exact_matches=False)


def session(name: str) -> str:
    return f"{name}.ts >= {OPEN} AND {name}.ts < {CLOSE}"


QUERIES = [
    Query("q01", "All AAPL quotes before 8:00", "KX query 1: all quotes before 8 AM",
          {"table": "quotes", "symbol": "AAPL", "to": "08:00", "select": ["ts", "bid", "ask", "bid_qty", "ask_qty"]},
          f"""SELECT ts, bid / 10000 AS bid, ask / 10000 AS ask, bid_qty, ask_qty FROM quotes
              WHERE symbol = 'AAPL' AND ts < {at('08:00')} ORDER BY seq""",
          lambda t, q, e: q.filter((pl.col("symbol") == "AAPL") & (pl.col("ts") < at("08:00")))
          .select("ts", dollars(pl.col("bid")), dollars(pl.col("ask")), "bid_qty", "ask_qty")),

    Query("q02", "Largest trade of each stock", "KX query 56: largest trade on each exchange (we have one exchange, so per stock)",
          {"table": "trades", "symbol": "all", "group_by": ["symbol"],
           "select": [{"fn": "max", "col": "qty"}, {"fn": "count"}]},
          "SELECT symbol, max(qty), count(*) FROM trades GROUP BY symbol ORDER BY symbol",
          lambda t, q, e: t.group_by("symbol").agg(pl.col("qty").max(), pl.len()).sort("symbol")),

    Query("q03", "Average mid per 10 minutes and stock",
          "KX queries 24 to 29: 10-minute average mid by symbol (plain mid here, no pivot, no fill)",
          {"table": "quotes", "symbol": "all", "from": "09:30", "to": "16:00", "group_by": ["bucket:10m", "symbol"],
           "select": [{"fn": "avg", "col": "mid"}]},
          f"""SELECT ts // {600 * SECOND} * {600 * SECOND} AS bucket, symbol, avg(bid::BIGINT + ask) / 20000 FROM quotes
              WHERE {session('quotes')} GROUP BY ALL ORDER BY bucket, symbol""",
          lambda t, q, e: q.filter(between("ts", OPEN, CLOSE))
          .group_by(pl.col("ts") // (600 * SECOND) * (600 * SECOND), "symbol")
          .agg((pl.col("bid").cast(pl.Int64) + pl.col("ask")).mean() / 20_000).sort("ts", "symbol")),

    Query("q04", "Average spread at the moment of a KO trade", "KX query 81: as-of join for one quiet instrument",
          {"table": "trades", "symbol": "KO", "asof": {"table": "quotes", "cols": ["spread"]},
           "select": [{"fn": "count", "col": "quote.spread"}, {"fn": "avg", "col": "quote.spread"}]},
          """SELECT count(q.ask - q.bid), avg(q.ask - q.bid) / 10000 FROM (SELECT * FROM trades WHERE symbol = 'KO') t
             ASOF LEFT JOIN (SELECT * FROM quotes WHERE symbol = 'KO') q ON t.seq > q.seq""",
          lambda t, q, e: asof(t.filter(pl.col("symbol") == "KO"), q.filter(pl.col("symbol") == "KO"))
          .select((pl.col("ask") - pl.col("bid")).count().alias("n"),
                  dollars((pl.col("ask") - pl.col("bid")).mean()).alias("spread"))),

    Query("q05", "Trades of the last ten minutes, each with its quote", "KX query 84: as-of join of ten minutes before the close",
          {"table": "trades", "symbol": "all", "from": "15:50", "to": "16:00",
           "asof": {"table": "quotes", "cols": ["bid", "ask"]}, "group_by": ["symbol"],
           "select": [{"fn": "count"}, {"fn": "avg", "col": "quote.bid"}, {"fn": "avg", "col": "quote.ask"}]},
          f"""SELECT t.symbol, count(*), avg(q.bid) / 10000, avg(q.ask) / 10000
              FROM (SELECT * FROM trades WHERE ts >= {at('15:50')} AND ts < {CLOSE}) t
              ASOF LEFT JOIN quotes q ON t.symbol = q.symbol AND t.seq > q.seq GROUP BY t.symbol ORDER BY t.symbol""",
          lambda t, q, e: asof(t.filter(between("ts", at("15:50"), CLOSE)), q).group_by("symbol")
          .agg(pl.len(), dollars(pl.col("bid").mean()), dollars(pl.col("ask").mean())).sort("symbol")),

    Query("q06", "Price statistics of NVDA per hour", "KX query 63: statistics over parts of the day (equal hours here)",
          {"table": "trades", "symbol": "NVDA", "group_by": ["bucket:1h"],
           "select": [{"fn": "count"}, {"fn": "min", "col": "price"}, {"fn": "max", "col": "price"},
                      {"fn": "avg", "col": "price"}, {"fn": "stddev", "col": "price"}]},
          f"""SELECT ts // {3600 * SECOND} * {3600 * SECOND} AS bucket, count(*), min(price) / 10000, max(price) / 10000,
              avg(price) / 10000, stddev_samp(price) / 10000 FROM trades WHERE symbol = 'NVDA' GROUP BY bucket ORDER BY bucket""",
          lambda t, q, e: t.filter(pl.col("symbol") == "NVDA").group_by(pl.col("ts") // (3600 * SECOND) * (3600 * SECOND))
          .agg(pl.len(), dollars(pl.col("price").min()).alias("low"), dollars(pl.col("price").max()).alias("high"),
               dollars(pl.col("price").mean()).alias("mean"), dollars(pl.col("price").std()).alias("sd")).sort("ts")),

    Query("q07", "Average price weighted by shares (VWAP), per stock", "KX query 46: size-weighted prices of a set of instruments (trades here, not quotes)",
          {"table": "trades", "symbol": "all", "from": "09:30", "to": "16:00", "where": [{"col": "kind", "op": "!=", "value": "cross"}],
           "group_by": ["symbol"], "select": [{"fn": "vwap"}, {"fn": "sum", "col": "qty"}]},
          f"""SELECT symbol, sum(price::BIGINT * qty) / (sum(qty) * 10000), sum(qty) FROM trades
              WHERE {session('trades')} AND kind <> 2 GROUP BY symbol ORDER BY symbol""",
          lambda t, q, e: t.filter(between("ts", OPEN, CLOSE) & (pl.col("kind") != 2)).group_by("symbol")
          .agg(((pl.col("price").cast(pl.Int64) * pl.col("qty")).sum() / (pl.col("qty").sum() * 10_000)).alias("vwap"),
               pl.col("qty").sum()).sort("symbol")),

    Query("q08", "One-minute candles of all stocks", "ours: open, high, low, close and volume",
          {"table": "trades", "symbol": "all", "from": "09:30", "to": "16:00", "group_by": ["symbol", "bucket:1m"],
           "select": [{"fn": "first", "col": "price"}, {"fn": "max", "col": "price"}, {"fn": "min", "col": "price"},
                      {"fn": "last", "col": "price"}, {"fn": "sum", "col": "qty"}]},
          f"""SELECT symbol, ts // {60 * SECOND} * {60 * SECOND} AS bucket, arg_min(price, seq) / 10000, max(price) / 10000,
              min(price) / 10000, arg_max(price, seq) / 10000, sum(qty) FROM trades WHERE {session('trades')}
              GROUP BY ALL ORDER BY symbol, bucket""",
          lambda t, q, e: t.filter(between("ts", OPEN, CLOSE)).group_by("symbol", pl.col("ts") // (60 * SECOND) * (60 * SECOND))
          .agg(dollars(pl.col("price").first()).alias("o"), dollars(pl.col("price").max()).alias("h"),
               dollars(pl.col("price").min()).alias("l"), dollars(pl.col("price").last()).alias("c"), pl.col("qty").sum())
          .sort("symbol", "ts")),

    Query("q09", "Spread weighted by time, per stock", "ours: each quote counts for as long as it lasted",
          {"table": "quotes", "symbol": "all", "from": "09:30", "to": "16:00", "group_by": ["symbol"],
           "select": [{"fn": "twavg", "col": "spread"}]},
          f"""WITH lasting AS (SELECT symbol, ask - bid AS spread, greatest(ts, {OPEN}) AS start,
                  least(coalesce(lead(ts) OVER (PARTITION BY symbol ORDER BY seq), {CLOSE}), {CLOSE}) AS stop
                FROM quotes WHERE ts < {CLOSE})
              SELECT symbol, sum(spread * (stop - start)::HUGEINT)::DOUBLE / sum(stop - start) / 10000
              FROM lasting WHERE stop > start AND spread IS NOT NULL GROUP BY symbol ORDER BY symbol""",
          lambda t, q, e: q.filter(pl.col("ts") < CLOSE)
          .select("symbol", (pl.col("ask") - pl.col("bid")).alias("spread"), pl.max_horizontal("ts", pl.lit(OPEN)).alias("start"),
                  pl.min_horizontal(pl.col("ts").shift(-1).over("symbol").fill_null(CLOSE), pl.lit(CLOSE)).alias("stop"))
          .filter((pl.col("stop") > pl.col("start")) & pl.col("spread").is_not_null())
          .group_by("symbol").agg((pl.col("spread").cast(pl.Float64) * (pl.col("stop") - pl.col("start"))).sum()
                                  / (pl.col("stop") - pl.col("start")).sum() / 10_000).sort("symbol")),

    Query("q10", "How many quotes were at least 5 cents wide", "ours: a condition on a computed column",
          {"table": "quotes", "symbol": "all", "from": "09:30", "to": "16:00", "where": [{"col": "spread", "op": ">=", "value": 0.05}],
           "group_by": ["symbol"], "select": [{"fn": "count"}]},
          f"SELECT symbol, count(*) FROM quotes WHERE {session('quotes')} AND ask - bid >= 500 GROUP BY symbol ORDER BY symbol",
          lambda t, q, e: q.filter(between("ts", OPEN, CLOSE) & (pl.col("ask") - pl.col("bid") >= 500))
          .group_by("symbol").agg(pl.len()).sort("symbol")),

    Query("q11", "Messages by type, all stocks", "ours: the widest scan",
          {"table": "events", "symbol": "all", "group_by": ["type"], "select": [{"fn": "count"}, {"fn": "sum", "col": "qty"}]},
          "SELECT type, count(*), sum(qty) FROM events GROUP BY type ORDER BY type",
          lambda t, q, e: e.group_by("type").agg(pl.len(), pl.col("qty").sum()).sort("type")),

    Query("q12", "Every TSLA message of one second", "ours: a needle in a haystack",
          {"table": "events", "symbol": "TSLA", "from": "10:00:00", "to": "10:00:01", "select": ["seq", "ts", "order_id", "qty"]},
          f"""SELECT seq, ts, order_id, qty FROM events WHERE symbol = 'TSLA' AND ts >= {at('10:00')} AND ts < {at('10:00:01')}
              ORDER BY seq""",
          lambda t, q, e: e.filter((pl.col("symbol") == "TSLA") & between("ts", at("10:00"), at("10:00:01")))
          .select("seq", "ts", "order_id", "qty")),
]
