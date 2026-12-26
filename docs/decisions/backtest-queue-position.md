# What is a place in the queue worth?

Code: [queue_study.hpp](../../engine/include/qb/backtest/queue_study.hpp), [queue_model.hpp](../../engine/include/qb/backtest/queue_model.hpp). Numbers: `results/queue-position.json`.

We repeat the test of [Moallemi and Yuan (2016 draft)](https://drupalgsb-test.paas.cc.columbia.edu/sites/default/files-efs/pubfiles/25461/queue-value-2016.pdf) on our own days. Their data is from August 2013, so our numbers are **not** a repeat of theirs. They are the same method on other data.

## The test

At random moments between 10:00 and 15:30 we drop two tiny orders at the best price: one at the back of the queue, one at the very front. Then we wait.

- **Filled:** by the queue rule in [backtest-fill-rules.md](backtest-fill-rules.md).
- **Canceled:** when somebody offers a better price on our side, or when all others at our price cancel. Then the order is worth 0.
- **Value of a fill:** the price we got, compared with the mid price one minute later, in ticks (cents), plus 0.3 ticks.

The 0.3 ticks are the money that Nasdaq paid for posting orders. The paper's text defines the value without it, but its Table 3 only adds up with it. For BAC: 0.60 filled times (0.5 half spread + 0.3 - 0.57 adverse selection) = 0.14, which is the printed value.

## What we changed, and why

| Paper | Ours | Reason |
|---|---|---|
| 1,000 orders a day | 10,000 moments a day | The orders are too small to disturb each other, so more of them cost nothing and remove noise |
| Back and front orders at separate moments, or not said | Both at the same moment | The day's luck cancels out in the difference |
| Fills only from orders behind ours | Also trades at a worse price, posted orders and hidden trades | Same rule as our backtester |

## Error bars

Orders of one day share that day's price moves, so 10,000 orders are not 10,000 independent answers. **Each day gets one vote**: its average. The error bar comes from how much the days differ, with Student's t for the small number of days.

For all five stocks together we first average over the stocks and then over the days, because stocks move together as well.

## The formula

The paper also calculates the value from three kinds of random events: trades, cancels, and price jumps. We solve its equations on a grid. Three checks:

1. Without cancels and with a simple law for trade sizes there is an exact answer. We match it to 4 digits.
2. We play the same random events out 200,000 times and get the same value.
3. With the paper's own inputs for BAC (its Table 1), the front of the queue comes out at 0.36 ticks, as printed.

**What we could not check:** the paper's value at the back. It depends on how the sizes of cancels are spread out. The paper fits a curve to them and does not print it. It is also not clear if the printed number of cancels covers one side of the book or both. With only the average size we get between 0.10 and 0.19, and the paper says 0.14.

For our own days, we measure all inputs on the same days and put the formula next to our backtest.

## Where the formula and our days differ

- The formula says that every upward price jump fills us. On our days, part of those jumps come from cancels, and then the test order is canceled as well. `emptied` in the curves file shows how many.
- The formula assumes jumps in both directions carry the same news every time. Real prices often jump back.
- Queues are far shorter now than in 2013 for most of these stocks, so front and back are closer together. That alone makes the difference smaller.
