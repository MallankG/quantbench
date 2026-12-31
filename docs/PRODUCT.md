# Product, on one page

## What it is

QuantBench is the research side of a trading firm in small: a database for market events, a backtester (a program that plays a past day again with your orders in it), an options pricer, a small prediction model, and tools that a language model can use safely. It is written in C++20 for Linux. A website shows it on a made-up market.

## Who it is for

- **The owner,** who wants to understand quant software by building all of it, and to be able to explain every line.
- **Interviewers and engineers,** who want to see a number, where it comes from, and what it cost.
- **Curious visitors,** who can press every button on the website without installing anything.

## The problem

It is easy to write a backtest that shows a profit, and hard to know if it is true. The usual mistakes are quiet ones: an order that would never have been filled, a look into the future, a test chosen after seeing the scores, a database race with one side set up badly. So every part here has something outside itself to be checked against, and the misses are published next to the hits.

## What each part does, and why it is there

| Part | What it does | Why it is there |
|---|---|---|
| **Tick database** | Stores every event of a day in small, checked columns. An event of 80 bytes takes 6.451 | Everything else reads from it. If it loses one event, all books after it are wrong |
| **Query engine** | Answers a typed question over millions of rows and says how many it read | People, the website and a language model need one safe door to the data |
| **Recorder** | Writes a live feed to a log first, and makes a database day of it at the end | A feed comes only once. A crash must not lose what was already logged |
| **Backtester** | Follows every real order, so that ours waits in the queue as it would have | The queue decides who gets the good fills |
| **Distributed runs** | Shares one large sweep of backtests between several machines | A sweep of many settings and days is slow on one computer. It only pays off on large runs |
| **Queue study** | Drops tiny test orders at the front and at the back of the queue | It repeats a published test, and shows what being early is worth |
| **Options pricer** | Five methods for one price, with sensitivities and an honest error | Each method checks the others |
| **Hedging lab** | Sells a made-up option and holds stock against it, on simulated and real prices | It joins pricer and tape, and shows where a textbook rule stops working |
| **Order flow study** | Measures how buying and selling pressure moves the price | It shows the difference between explaining a move and predicting one |
| **Price-move model** | A small neural network, trained in Python, run by hand-written C++ | To see if it beats a straight line after costs. If it does not, it is dropped |
| **Ask the tape** | A language model turns a question into a plan, and C++ checks and runs it | People ask in words. The engine makes sure that only real columns count |
| **Research assistant** | A language model tries approved settings, and every try is logged | Trying many ideas finds luck. The log and the score take that into account |
| **Website and server** | Shows all of it live on made-up days | A number that you can play with is easier to trust |

## What you can do with it

| You want to | You use |
|---|---|
| Try it without installing anything | [quantbench-one.vercel.app](https://quantbench-one.vercel.app) |
| Turn a Nasdaq day into a database, and prove that nothing was lost | `qb_ingest`, then `qb_ingest --verify` |
| Ask a question | `qb_query`, or the page "Database" |
| Test a market maker | `qb_backtest`, or the page "Backtester" |
| Try many settings on many days | `qb_sweep` on one machine, `qb_coordinator` and `qb_worker` on several |
| Price an option in five ways | `qb_price`, or the page "Options" |
| Record a live feed and kill it in the middle | `engine/scripts/record_demo.sh` |
| Repeat a score | The script named in [TESTING.md](TESTING.md) |
| Know why something is built this way | The [decision pages](decisions/README.md) |

## What makes it good

1. **Correct first.** Fast code has a slow, simple twin, and the two must agree.
2. **Three columns.** What others published, what this code gives on the same data, and what it gives on new data never mix.
3. **Misses count.** A missed target stays in the table, with how far and why.
4. **Limits stand outside the AI.** A model may suggest. Plain numbers decide.

## What it is not

It is not a trading system. No order leaves the program. It is no investment advice and no proof that any strategy earns money: on real days, the market makers here lose money after costs or end too close to zero to tell. It is also not a general database. It answers one kind of question about three fixed tables.
