# Delay, costs and the risk gate

Code: [desk.hpp](../../engine/include/qb/backtest/desk.hpp), [backtester.hpp](../../engine/include/qb/backtest/backtester.hpp).

## Delay

What a strategy decides after an event at time `t` reaches the exchange at `t + latency`. Until then the old state counts. So a cancel can lose the race against a fill, and a new order can arrive after the price has moved.

One number covers the whole round: receiving the data, thinking and sending. Splitting it into parts would change nothing, because only the sum decides who is first.

At most one request per side is under way, as in LatencyEngine's trader. The strategy says which quotes it wants. The desk walks there in single steps.

## No peeking

The backtester is fed one event at a time and has no access to later ones. A test replaces everything after 9:35 with another market and checks that all earlier decisions and fills stay the same.

## Costs

Two settings, in dollars per share: one for quotes that others trade with, and one for closing the position at the end. Results always show profit before and after costs.

The defaults, $0.001 and $0.004, are an **assumption**, not a price list. They stand for a small trader who pays a broker more than the exchange gives back. Large firms get money back for posting orders. The study of real days shows that case too.

## End of the day

At the end of the session the quotes are pulled. What is left is sold or bought back at the prices then shown, level by level. So a strategy cannot hide a loss in an open position. If something can't be closed, the answer says how many shares (`left_over`).

## Risk

Every order goes through `le::RiskGate`, also the closing ones, with simulated time as its clock. The limits stand on their own: position, order size, distance from the last prices, and orders per second. A strategy can't change them.

## Two markets, one desk

| | Past day | Simulated market |
|---|---|---|
| Prices | Real | Made up |
| Others react to us | No | Yes |
| Fills | Decided by the rules in [backtest-fill-rules.md](backtest-fill-rules.md) | Real trades in LatencyEngine's matching engine |
| Use | Results | Testing behaviour |

The strategy sees the same thing in both: a book without its own orders. So the same code runs in both.

## Repeatable

A 64-bit fingerprint covers each request and each fill, in order. The same day and settings give the same fingerprint, on one thread or many.
