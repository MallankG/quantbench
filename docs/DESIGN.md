# Design

How the parts fit together, and where each choice is explained. The exact formats between the parts are in [CONTRACTS.md](CONTRACTS.md), the reasons with their costs in the [decision pages](decisions/README.md).

**Contents:** [Whole picture](#the-whole-picture) · [One message](#the-path-of-one-message) · [Storage](#storage-format) · [Queries](#a-query) · [Backtester](#backtester-clock-and-fills) · [Studies](#studies-on-top-of-the-backtester) · [Many machines](#one-run-on-many-machines) · [Pricer](#options-pricer) · [Model](#price-move-model-and-its-runner) · [Recorder](#recorder) · [Server](#server-and-website) · [AI fences](#the-ai-fences) · [Code rules](#code-rules)

## The whole picture

```mermaid
flowchart TB
  subgraph in [Data comes in]
    N[Nasdaq day file, cut to 20 stocks] --> DEC[ItchDecoder]
    X[LatencyEngine's live feed] --> REC[Recorder] --> LOG[(Log)] --> EOD[End of day]
  end
  subgraph store [Stored once]
    DEC --> DW[DayWriter] --> DB[(One folder per day)]
    EOD --> DB
  end
  subgraph use [Used many times]
    DB --> QE[Query engine]
    DB --> BT[Backtester]
    DEC --> BT
    DEC --> FL[Order flow and model rows]
    FL --> PY[Training in Python] --> RUN[Model runner in C++]
  end
  BT <--> CL[Coordinator and workers,<br/>for large sweeps]
  BT --> LAB[Queue study, market maker, hedging lab]
  PR[Options pricer] --> LAB
  QE --> SRV[qb_server]
  BT --> SRV
  PR --> SRV
  RUN --> SRV
  SRV --> WEB[Website]
```

Everything in C++ is header-only, in namespace `qb`, under `engine/include/qb/`. LatencyEngine is a library beside it (`le::`), fetched at one pinned commit. The studies read day files directly, because they need every event in order and no column storage. The server reads the database.

## The path of one message

A Nasdaq file is a long list of small binary messages (format ITCH 5.0). One of them, "add 100 shares to buy at $187.32", goes through these steps:

```mermaid
sequenceDiagram
  participant F as Day file
  participant D as ItchDecoder
  participant W as DayWriter
  participant B as BookBuilder
  participant T as Table files
  F->>D: 36 bytes
  Note over D: LatencyEngine checks length, price, size, side
  D->>W: Event, 48 bytes, seq 1,204,551
  W->>T: one value to each of ten columns
  W->>B: apply(event)
  B-->>W: Quote, only if a best price or size changed
  B-->>W: Trade, only if shares traded
  W->>T: rows for quotes and trades, with the same seq
```

- **Event** ([event.hpp](../engine/include/qb/common/event.hpp)) is the one struct that every part speaks. A price is a whole number of 1/10000 dollar, never a fraction. A time is nanoseconds since midnight in New York.
- **`seq`** is the message's place in the day's file, counted over all stocks. It puts events, quotes and trades back in exact order, also when many share a nanosecond.
- A trade is reported *before* the book changes and a quote *after* it, so the trade sees the market it happened in.

To prove that nothing is lost, `qb_ingest --verify` walks through the file and the database together and compares events and books after every message.

## Storage format

`<root>/<day>/<stock>/<table>.qbt`, with three tables: `events`, `quotes`, `trades`. Market-wide events stand under `_MARKET`.

```
file     blocks of 65,536 rows, column by column, then a footer
footer   for each block of each column: lowest, highest, place, size, checksum
```

- **Columns, not rows.** A question about prices never reads the order ids.
- **Lowest and highest value per block** let a query skip blocks. This works well for time, which is sorted, and badly for share sizes, where every block holds small and large ones.
- **Six ways to store a block.** The writer works out the size of each and takes the smallest. Bit-packing gives a number only the bits it needs. Few large values are "patched": their upper bits go to a small list, so they do not make 256 neighbours wide. See [storage-codecs](decisions/storage-codecs.md).
- **Order ids by meaning.** They jump back and forth, so they are stored as "the 12th newest order". See [storage-order-ids](decisions/storage-order-ids.md).
- **A day appears in one step.** It is built in a hidden folder, flushed, then renamed. A reader sees the old day or the new one, never a mix. See [storage-files](decisions/storage-files.md).
- **Reading is memory-mapped:** the kernel shows the file as memory. See [storage-mmap-or-io-uring](decisions/storage-mmap-or-io-uring.md).

One real day (9 December, 20 stocks): 993.200821 MB as a raw file, 271.437249 MB in the database, which also holds the quotes and trades. An event takes 6.451 bytes on disk and 80 as plain numbers.

## A query

A question is a small JSON plan, not SQL ([query-plan-not-sql](decisions/query-plan-not-sql.md)).

```mermaid
flowchart LR
  J[JSON plan] --> C[Check every name,<br/>money to whole numbers]
  C -- unknown name --> X[Refusal with<br/>the valid choices]
  C --> K[Skip blocks by<br/>lowest and highest]
  K --> U[Units of one block]
  U --> P[Threads take units,<br/>idle ones take from busy ones]
  P --> V[2,048 rows at a time:<br/>decode, select, join, add up]
  V --> M[Combine in block order] --> A[Rows, notes,<br/>plan as run, rows read]
```

- **2,048 rows at a time** keep the numbers in the CPU's fast memory and spread the cost of deciding what to do ([query-engine-batches](decisions/query-engine-batches.md)).
- **As-of join:** for each trade, the latest quote *before* it, by `seq`. Never the quote that the trade itself caused.
- **Same bits for any number of threads.** Prices and shares are added as 128-bit whole numbers. Fractions are added per block, and blocks are combined in their order.
- **Work stealing** is there for uneven work. In our test the gain over an even split was small, too small to call it proven on a shared machine (`engine-steal-4t` and `engine-even-4t` in the results).

## Backtester: clock and fills

The clock is the tape. There is no other time: an event at time `t` arrives, and everything happens in this order ([backtester.hpp](../engine/include/qb/backtest/backtester.hpp)).

```mermaid
flowchart TB
  E[Next event at time t] --> A[First: our requests that landed before t<br/>change our orders]
  A --> B[Second: the event may fill our orders,<br/>judged by the book before it]
  B --> C[Third: the real book takes in the event]
  C --> D[Fourth: the strategy sees it and may<br/>ask for new quotes]
  D --> R{{RiskGate}} -- yes --> S[On its way.<br/>Lands at t + delay]
  R -- no --> N[Counted, not sent]
  S -.-> A
```

- **No look into the future.** The backtester gets one event at a time and holds no later ones. A test changes the future and checks that earlier decisions stay the same.
- **One delay** covers the whole round of receiving, thinking and sending. A cancel can lose the race against a fill. At the same nanosecond the real event goes first, so we never win a tie.
- **The queue rule.** Every real order has an arrival number. Ours gets the number of the last message before it landed. When an order that arrived after ours is hit at our price, ours would have been hit first. The `queue` rule has four such cases, and the `strict` rule counts only trades at a worse price than ours. Reporting both gives a range ([backtest-fill-rules](decisions/backtest-fill-rules.md)).
- **Risk.** LatencyEngine's `RiskGate` checks every order: size, position, distance from the price, message rate. The limits are set from the request before the run starts. A strategy cannot change them while it runs.
- **Costs** are settings, and results always come before and after them. At the end of the session the position is closed at the prices then shown, so no loss hides in it.
- **Repeatable.** A fingerprint covers each request and each fill.

The second market is simulated: LatencyEngine's matching engine and its crowd of random traders. There others do react to us. We use it to test behaviour, not for results.

## Studies on top of the backtester

| Study | What it asks | What came out |
|---|---|---|
| Queue position | Is the front of the queue worth more than the back? | Yes, for each of the five stocks. On average 0.0361 ± 0.0072 ticks, against 0.126 in 2013. For CSCO and INTC even the front came out below zero, though zero is inside the error bars. [Page](decisions/backtest-queue-position.md) |
| Market maker | Does the strategy of Avellaneda and Stoikov match its paper? | In their simulation yes. On real days the result is just below zero, close enough that a few days cannot tell, and the two plain makers lose money. [Page](decisions/backtest-hedging-and-market-making.md) |
| Hedging lab | Do four times as many hedges halve the error? | On simulated prices nearly (1.948 ± 0.018 times). On real prices only 1.204 times, because the volatility of the next hour is not known |
| Order flow | How much of a price move does it explain? | Most of the same minute, nothing of the next |

The hedging lab trades at the mid price of the tape plus a fixed cost per share. Its stock orders do not wait in the queue.

## One run on many machines

A large sweep can be shared by several machines ([distributed-runs](decisions/distributed-runs.md)). It only pays off when there is a lot to calculate.

```mermaid
flowchart LR
  P[Plan: settings,<br/>stocks and days] --> C[Coordinator]
  C -- jobs --> W1[Worker 1]
  C -- jobs --> W2[Worker 2]
  W1 -- "alive, answers, room for more" --> C
  W2 -- "alive, answers, room for more" --> C
  C -- "each answer, before it is confirmed" --> L[(Log)]
  C -- "each stock and day once" --> W2
  C --> F[One file, the same bytes<br/>as from one machine]
```

| What goes wrong | What happens |
|---|---|
| A worker dies or freezes | After five seconds of silence its jobs go to others |
| It was only slow and answers later | The answer is taken, if it is the first. If it is the second, it must be the same |
| A message gets lost or comes twice | The worker says everything again. Old messages are known by their number and ignored |
| Two answers differ | The job ends with an error, and the run says so |
| The coordinator is killed | It reads its log and goes on. Workers repeat what was not confirmed |
| The last jobs are with a slow worker | Idle workers get copies, and the first answer wins |
| A processor rounds in another way | The worker is refused before it gets a job ([distributed-same-digits](decisions/distributed-same-digits.md)) |

## Options pricer

`price_all` answers one option with every method that fits it ([pricer-methods](decisions/pricer-methods.md)).

| Method | Idea | Used for |
|---|---|---|
| Black-Scholes formula | One direct calculation | Options that can be used only at the end |
| Binomial tree (Leisen-Reimer) | The price goes up or down in small steps, then work back | A quick American price |
| Finite differences | A grid of prices and times, walked back from the end | The reference for American options |
| Monte Carlo | The average over many random paths | Payoffs that depend on the whole path |
| Longstaff-Schwartz | Monte Carlo that learns when waiting is worth more | Early use, and later many stocks |

- **Greeks** (how the price reacts to each input) come from a tape: the code records each step of a calculation and walks back once. For a simulation's gamma it weights the paths instead, because the slope of the payoff jumps.
- **Implied volatility** follows the slope (Newton), and falls back to halving a range that must hold the answer.
- **Lists of options** go through AVX2, four at a time, with our own `exp`, `log` and normal distribution.

## Price-move model and its runner

```mermaid
flowchart LR
  E[Events] --> R[flow_rows.hpp<br/>one row per ten book changes]
  R --> T[Training rows] --> PY[PyTorch] --> Q[.qbm file]
  R --> P[Predictor] --> U[Runner]
  Q --> U --> O[Chances: up, flat, down]
```

- **One file makes the rows for training and for live use,** so the two cannot drift apart ([model-rows-and-labels](decisions/model-rows-and-labels.md)).
- **The network** is MLPLOB, made of plain matrix layers. The public test is FI-2010 ([model-fi2010-setup](decisions/model-fi2010-setup.md)). For our own days, the rule that decides if it may stay was fixed before the test days were opened ([model-keep-or-drop](decisions/model-keep-or-drop.md)).
- **The runner** takes all memory at the start and none later. The order of additions is fixed, so one window alone and one in a group of 64 give the same bits ([model-runner](decisions/model-runner.md)).
- **As a trading signal** the model fits the hook of the backtester (`PriceMoveSignal`), and a test covers that. No published result uses it: `maker_ofi` moves its quotes by plain order flow.

## Recorder

```mermaid
flowchart LR
  A[Feed A] --> RX[Receive thread]
  B[Feed B] --> RX
  G[Repairs] --> RX
  RX -- lock-free queue --> WR[Writer thread] -- flush every 10 ms --> LOG[(Log)]
  LOG --> END[End of day] --> DB[(Database)]
```

The receive thread only copies, so a slow disk cannot make it miss packets. A message counts as logged when the flush that covers it has returned. A lost packet, a full queue, a disk error and a crash all end in one sentence, "the next number I need is N", and take one repair path ([recorder-log](decisions/recorder-log.md)). If the exchange no longer has the messages, the recorder notes the hole and takes a snapshot of the books ([recorder-holes](decisions/recorder-holes.md)).

## Server and website

`qb_server` is one read-only program. All limits sit in one frame, [api.hpp](../engine/include/qb/server/api.hpp), so that no handler can forget them ([query-server](decisions/query-server.md)).

| Limit | Value |
|---|---|
| Body of a request | 64 KB |
| Visitors served at once | 8, and 64 more may wait |
| One query | 2 seconds, 50 million rows, 100,000 cells, 1,000 rows back |
| Threads for one query | at most 4, and only one query at a time gets the extra ones |
| Prices, backtests, hedges, predictions | 2 at a time. The others wait up to 8 seconds, then get "busy" (503) |
| One option price | 2,000 steps, 1 million paths, 5 million path dates |
| One simulated hedge request | 20 million steps |

The site is React and only files. The host sends `/api` to the server's container and everything else to the files. The container builds its own made-up days from a fixed seed, so no real market data is on the site. When the server does not answer, the site shows a recorded example and says so.

## The AI fences

A language model is never part of the C++ and never part of this repository. It connects from outside through MCP, a standard way to give an AI tool access to a program.

```mermaid
flowchart LR
  LM[Language model] -- list_data, run_query, refuse --> S1[qb_mcp] --> QE[Query engine checks the plan]
  LM -- list_settings, run_backtest,<br/>read_log, write_report --> S2[research.lab] --> BT[Backtester]
  S2 --> TL[(Trial log,<br/>only grows)]
  BT --> RG{{RiskGate}}
```

- **Ask the tape** may only fill in a plan. The engine checks it, and the answer always carries the plan ([ask-the-tape](decisions/ask-the-tape.md)). The 100 test questions have answers worked out in two ways ([ask-gold-answers-twice](decisions/ask-gold-answers-twice.md)).
- **The research assistant** may only change approved settings within a range. Every try is logged, also refusals. The final days are refused by its Python program before any file is opened ([research-assistant-fences](decisions/research-assistant-fences.md)). It is tested on markets where the truth was planted ([research-planted-markets](decisions/research-planted-markets.md)).
- **Neither can send an order.** There is nothing in the program to send one to.

## Code rules

The [conventions of LatencyEngine](https://github.com/MallankG/LatencyEngine/blob/main/docs/DESIGN.md) hold here too, with `qb` and `QB_`. The three that matter most: no floating point for prices, check input once at the edge, and a fixed seed for everything random.
