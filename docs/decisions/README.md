# Decision pages

One page for each big choice: the problem, the options, what we picked, what it costs, and how to check it. Start with the ones in bold.

## Storage

- **[storage-codecs](storage-codecs.md)**: our own patched bit-packing, chosen per block, and where the FastPFor library is still faster.
- [storage-files](storage-files.md): one folder per day, one file per table, and the whole day appears in one step.
- [storage-mmap-or-io-uring](storage-mmap-or-io-uring.md): memory-mapped files, because most reads come from memory anyway.
- [storage-order-ids](storage-order-ids.md): an order id is stored as "the 12th newest order".

## Queries and server

- **[query-engine-batches](query-engine-batches.md)**: 2,048 rows at a time, and the same bits for any number of threads.
- [query-plan-not-sql](query-plan-not-sql.md): a small typed plan in JSON that is checked before it runs.
- [query-database-race](query-database-race.md): how the race with DuckDB and Polars is kept fair, and what it does not show.
- [query-server](query-server.md): a small read-only server with one frame for all limits.

## Backtester

- **[backtest-fill-rules](backtest-fill-rules.md)**: when our order would have traded, in four cases, with a strict rule as the lower end.
- [backtest-queue-position](backtest-queue-position.md): what a place in the queue is worth, by the method of Moallemi and Yuan.
- [backtest-time-money-and-risk](backtest-time-money-and-risk.md): delay, costs, the end of the day and the risk gate.
- [backtest-hedging-and-market-making](backtest-hedging-and-market-making.md): the hedging lab and the market maker, in the papers and on real days.

## Many machines

- **[distributed-runs](distributed-runs.md)**: workers borrow jobs, each answer counts once, and when it pays off.
- [distributed-same-digits](distributed-same-digits.md): why two processors can disagree in the last digit, and how we stop it.
- [distributed-race](distributed-race.md): the same jobs with Ray.
- [distributed-recorded-run](distributed-recorded-run.md): why the website plays a recording.

## Options

- **[pricer-methods](pricer-methods.md)**: five methods for one price, which one to trust when, and one finding about BENCHOP.

## Price-move model

- [model-rows-and-labels](model-rows-and-labels.md): what the model sees, what it must guess, and one file for training and live use.
- [model-fi2010-setup](model-fi2010-setup.md): what we copied from the sources on FI-2010, and what we changed.
- **[model-keep-or-drop](model-keep-or-drop.md)**: the rule that decides about the network, written before the test days were opened.
- [model-runner](model-runner.md): the network in C++, without memory requests, with the same bits for any group size.

## Recorder

- [recorder-log](recorder-log.md): a log first, flushed in groups, and one repair path for every failure.
- [recorder-holes](recorder-holes.md): what to do when messages are gone for good.

## Language model

- [ask-the-tape](ask-the-tape.md): the model fills in a plan. It writes no SQL and no code.
- [ask-gold-answers-twice](ask-gold-answers-twice.md): each test answer is worked out in two ways that share no code.
- **[research-assistant-fences](research-assistant-fences.md)**: the limits are in the program, not in the instructions.
- [research-planted-markets](research-planted-markets.md): testing the assistant on markets where the truth is known.
