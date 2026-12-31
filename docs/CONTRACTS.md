# Contracts between the parts

The parts are built separately, so what crosses a border is written down here first. Change this page and the code in one commit.

```
ITCH bytes -> ItchDecoder -> Event -> DayWriter -> files -> Database -> Query engine -> JSON
                               |                                |
                               +--> BookBuilder -> Quote, Trade |
                               +--> Backtester  <---------------+
```

## 1. Events (done: `qb/common/event.hpp`, `qb/ingest/*.hpp`)

`Event`, `Quote`, `Trade`. Price is an integer in 1/10000 dollar. Time is ns since midnight, New York. `seq` counts every message of the day's file.

## 2. Tick database (`qb/tickdb/`)

Folders: `<root>/<YYYY-MM-DD>/<SYMBOL>/<table>.qbt`. Market-wide system events use the symbol `_MARKET`. Three tables:

| Table | Columns (all read as int64) |
|---|---|
| `events` | seq, ts, order_id, aux, qty, price, type, side, flag, code |
| `quotes` | seq, ts, bid, ask, bid_qty, ask_qty |
| `trades` | seq, ts, qty, price, aggressor, kind, cross |

The recorder adds one system event of its own, code `G` in `_MARKET`: `qty` messages are missing here, and the exchange could not send them again. The events behind it with lower seq numbers than the next real message bring the books up to date from a snapshot. The first of them has the same seq as the `G` event; no other two events share one.

Blocks of 65,536 rows. Each block of each column keeps min, max and a checksum.

`#include "qb/tickdb/database.hpp"` to read, `"qb/tickdb/day_writer.hpp"` to write. `Database` opens every table when it is made, so it is safe from many threads and shows that moment: make a new one to see new days. `symbols()` lists stocks only, not `_MARKET`. `TableCursor` walks a table row by row; `event_at`, `quote_at` and `trade_at` in `schema.hpp` turn decoded columns into structs.

Every block of a column is read alone, with one exception: decoding `order_id` or `aux` also decodes `type`. They are the slowest columns, so leave them out when a query does not need them.

```cpp
namespace qb {
struct ColumnInfo { std::string name; };
struct BlockStats { std::int64_t min, max; std::uint32_t rows; };

class DayWriter {                       // one day, many stocks, bounded memory
  DayWriter(std::string root, std::string day, WriterOptions = {});
  void append(std::string_view symbol, const Event&);   // in seq order per stock;
                                        // derives quotes and trades with BookBuilder
  DayReport finish();                   // flush, fsync, rename. Nothing is visible before this
};
class Table {                           // memory-mapped, read-only, safe from many threads
  std::uint64_t rows() const; std::size_t blocks() const;
  int column(std::string_view name) const;              // -1 when there is none
  BlockStats stats(int column, std::size_t block) const;
  std::uint32_t decode(int column, std::size_t block, std::int64_t* out) const;  // out: 65,536 + 64
};
class Database {
  explicit Database(std::string root);
  std::vector<std::string> days() const; std::vector<std::string> symbols(std::string_view day) const;
  const Table& table(std::string_view day, std::string_view symbol, std::string_view table) const;  // throws
  template <class F> void scan_events(std::string_view day, std::string_view symbol, F&&) const;   // const Event&, in order
};
}
```

## 3. Query plan (`qb/query/`)

A plan is JSON. The engine checks every name before it runs, and refuses with a clear message that names the valid choices. Money comes out in dollars (`price / 10000`).

```json
{
  "table": "quotes",
  "day": "2025-12-09",
  "symbol": "AAPL",
  "from": "09:30", "to": "16:00",
  "where": [{"col": "spread", "op": ">", "value": 0.01}],
  "asof": {"table": "quotes", "cols": ["bid", "ask", "mid"]},
  "group_by": ["bucket:1m"],
  "select": [{"fn": "avg", "col": "spread", "as": "avg_spread"}],
  "order_by": [{"col": "avg_spread", "dir": "desc"}],
  "limit": 1
}
```

- `day`, `symbol`: one name, a list, or `"all"`. Both are required. `from` is included, `to` is not; without them the whole day counts.
- `where` ops: `= != < <= > >= in`. All conditions must hold.
- Missing values (no buyer, so no `bid` and no `spread`) never match a condition, are never counted, and come back as null.
- `asof`: for each row (normally a trade), the latest quote before it, by `seq`: never the quote that the trade itself caused. Joined columns are named `quote.bid`, `quote.ask`, `quote.mid`...
- `group_by`: `bucket:<n>(ms|s|m|h)` (its output column is called `bucket`), `symbol`, `day`, or a column with few values (`type`, `side`, `kind`, `aggressor`, `cross`, `code`).
- `select` functions: `count sum avg min max first last stddev`, `vwap` (trades), `twavg` (time-weighted average; quotes). Default names: `count`, `avg_spread`, `last_quote.mid`; choose your own with `as`. `twavg` also gives a line for a bucket in which no quote changed. Without functions, `select` lists plain columns and rows come back.
- Computed columns: quotes `spread mid imbalance`; trades `notional`.
- `order_by` names output columns. Without it, groups come in the order of `group_by` and rows in the order of day, symbol and seq.
- `limit` is at most 1,000 rows.
- `type` of an output column: `int`, `real`, `money` (dollars), `time` ("09:30:00", with nanoseconds when there are any), `text`.

Answer: `{"columns": [{"name","type"}], "rows": [[...]], "stats": {"rows_scanned","rows_matched","blocks_read","blocks_skipped","micros","threads"}, "plan": {...as run...}, "notes": ["..."]}`. Refusal: `{"error": {"code": "unknown_column", "message": "...", "choices": [...]}}`.

## 4. HTTP (`apps/qb_server.cpp`, all under `/api`)

| Method, path | Body | Answer |
|---|---|---|
| GET `/health` | | `{ok, version, commit, data: "made-up", days, symbols, uptime_s}` |
| GET `/schema` | | tables, columns with a plain-word description and unit, days, symbols |
| POST `/query` | plan | as above |
| GET `/ask` | | `[{id, question, plan, note, refused?}]`: prepared questions (`engine/ask/prepared.json`), no language model behind it. `refused: true`: the engine must refuse this plan, and the note says why |
| GET `/book?day&symbol&time&levels` | | `{ts, bids: [[price, qty, orders]], asks, trading, last_trade}` |
| GET `/candles?day&symbol&bucket` | | `[{t, o, h, l, c, v}]` |
| POST `/price` | `{type: "put"/"call", style: "american"/"european", spot, strike, rate, dividend, vol, years, steps?, paths?}` | `{methods: [{name, price, error, micros, delta, gamma, vega, theta, note}], reference}` |
| POST `/implied-vol` | same with `price` instead of `vol` | `{vol, iterations: [{vol, price, step: "start"/"newton"/"bisect"}]}` |
| POST `/backtest` | `{day, symbol, strategy: "maker"/"maker_ofi"/"avellaneda_stoikov", params, latency_us, fee_per_share, fill_rule: "queue"/"strict"}` | `{summary: {pnl_before, pnl_after, fills, shares, max_position, rejected}, curve: [{t, before, after, position, mid}], fills: [...first 200], hash, micros, caveat}` |
| POST `/hedge` | `{source: "simulated"/"tape", rebalances: [..], cost_per_share, paths, ...}` | `{points: [{rebalances, error, cost, error_se, mean, total, rule}], unit, options, caveat}` |
| POST `/predict` | `{day, symbol, time}` | `{probs: {down, flat, up}, micros, caveat}` |

Prices: `error` and each Greek can be `null` where a method does not give it. Vega is per 1.00 of volatility, theta per year. `qb::answer_price(body)` and `qb::answer_implied_vol(body)` in `qb/pricer/price_all.hpp` take the JSON body and return the answer. They throw `qb::PricerError` (`code`, `what()`) for a 400. One `/price` call can take about half a second of one core, so limit how many run at once.

`ts` and `t` are texts like "09:30:00". `last_trade` is `{price, qty, time}` or null. `/book` shows the moment just before `time`.

`/backtest`: `from`, `to` (default `"09:31"`, `"15:55"`) and `taker_fee_per_share` (for closing the position at the end) are optional. `params`: `quote_qty max_position half_spread skew_per_100 signal_move signal_half_life gamma sigma k`, money in dollars. The answer also holds `events` and `request` (as run).
`/hedge`: all numbers in `points` are in percent of the option's price at the start (`unit` says so), because on the tape options of many sizes are mixed. `error` is the standard deviation of the profit before costs, `rule` is Derman and Kamal's value for it. `error_se` is null for a single day, which cannot show how much days differ. For `tape`, `minutes` is the life of one option. The caller looks up `day` and `symbol` and passes the prices in.

Errors use `{"error": {"code", "message"}}` with status 400, 404, 405 or 413; 503 `busy` when too many ask for calculations at once; 500 without details when it was our fault. To add addresses, write a function `add_..._routes(Api&)` in one header in `qb/server/` and call it in `apps/qb_server.cpp`. The server is read-only, limits body size (64 KB), threads and work per request.

## 5. Model file `.qbm` (`qb/model/`, written by `python/qb_models/export.py`)

`"QBM1"`, then `uint32` header length, then a JSON header, then zero bytes up to a multiple of 64, then the tensors as little-endian float32, each starting at a multiple of 64 from the start of the tensor area.
Header: `{"arch": "mlplob", "version": 1, "config": {...}, "features": [...], "normalize": {"mean": [...], "std": [...]}, "tensors": [{"name", "shape", "offset"}], "trained_on": "...", "labels": ["up","flat","down"]}`.

## 6. Results (`results/*.json`)

Every score on the site and in the README comes from these files. A file is a list of:

```json
{
  "id": "lsm-put-36-20-1",
  "suite": "option-prices",
  "name": "American put, stock 36, volatility 20%, 1 year",
  "metric": "price", "unit": "dollars", "better": "match",
  "published": {"value": 4.478, "error": null, "source": "Longstaff and Schwartz (2001), Table 1", "url": "https://..."},
  "reproduced": {"value": 4.4779, "error": null, "note": "grid, 2,000 x 2,000"},
  "own": null,
  "status": "done",
  "why": "",
  "run": {"machine": "...", "data": "...", "code": "abc123", "settings": "...", "date": "2026-12-26"}
}
```

- `reproduced`: the same test as the source, on the same data. `own`: the same method on data the source did not use. Never put one in the other's place.
- `status`: `done` (within tolerance of the published number, or nothing to compare), `missed` (ran, but further off than allowed; `why` says how far and what was tried), `not_run` (`why` says why).
- `error` is half of a 95% interval, in the same unit, or null when the number is exact.
- `scripts/check_results.py` refuses a file that breaks these rules.

### Curves (`results/curves/*.json`)

For charts such as speed against accuracy. A file is one curve chart, or a list of them. Everything else about the run (machine, data, code) stands in the result rows of the same suite.

```json
{
  "id": "speed-accuracy-put", "suite": "option-speed",
  "title": "Time against error, American put",
  "x": {"label": "Time", "unit": "microseconds", "log": true},
  "y": {"label": "Error", "unit": "dollars", "log": true},
  "series": [{"name": "Binomial tree", "points": [[12.5, 0.004], [48.1, 0.001]]}],
  "note": "One dot for each number of steps."
}
```

A point is `[x, y]` or `[x, y, error]`, with `error` as above. At most four series. A file in another shape is fine for readers, but the website does not draw it. The website copies both folders with `npm run sync-results` in `web/`; its tests fail when the copy is old.

## 7. One run on several machines (`qb/cluster/`, `apps/qb_coordinator.cpp`, `apps/qb_worker.cpp`)

**The plan.** One setting on one stock and day is one job. `days` and `symbols` may be left out, and then all count. A plan with a test day (17 or 18 December 2025) is refused, and so is one that contains the same job twice.

```json
{"days": ["2026-01-05"], "symbols": ["ACME", "BOLT"],
 "base": {"to": "15:00"},
 "grid": {"strategy": ["maker", "maker_ofi"], "latency_us": [50, 100], "params": {"half_spread": [0.005, 0.01]}}}
```

Instead of `base` and `grid` there may be `settings`, a list of single settings. A setting has the fields of `/backtest` in section 4.

**Fingerprints.** `key` of a job: its settings as run, the fingerprint of its data file, and the code version. The code version is the commit and a fingerprint of 100,000 calculations and three short backtests on this machine.

**HTTP on the coordinator.** All worker traffic is one kind of message.

| Method, path | Body | Answer |
|---|---|---|
| POST `/sync` | `{worker, name, version, turn, finished: [[key, answer]], failed: [[key, error]], holding: [key], loaded: [data], want, idle}` | `{state: "go"/"done"/"refused"/"stale", message, lease_ms, jobs: [[key, data, request]], drop: [key]}` |
| GET `/data/<fingerprint>` | | the `events.qbt` of one stock and day |
| GET `/status` | | counts, for people |

- `turn` grows with each message of a worker. A message with an old number is answered with `stale` and changes nothing.
- `holding` is the whole truth about a worker: a job that the coordinator thinks it has, and that is not in the list, goes back.
- A worker repeats `finished` until an answer to that message arrives. The coordinator answers only after the log is on the disk.
- `answer` is a text and is compared as a text: `{"events", "hash", "summary"}`.

**The log.** The recorder's format, with one record `[key, answer, second different answer or ""]` for each result. Several runs may share a log.

**The final file.** `{version, jobs, fingerprint, results: [{key, data, request, answer}]}`, in the order of the plan, with `error` in place of `answer` when a job failed. No time and no machine is in it, so the same work gives the same bytes anywhere.

**The record of a run** (`--story`). One JSON line for each step: `{"t": milliseconds, "what": "borrowed", "worker": "w1", "job": 17}`. `what` is `started`, `joined`, `borrowed`, `copied`, `finished`, `repeated`, `disputed`, `failed`, `lost`, `refused` or `ended`.
