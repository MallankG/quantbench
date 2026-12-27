# The hedging lab and the market maker

Code: [hedge.hpp](../../engine/include/qb/backtest/hedge.hpp), [paper_simulation.hpp](../../engine/include/qb/backtest/paper_simulation.hpp), [strategies.hpp](../../engine/include/qb/backtest/strategies.hpp). Numbers: `results/hedging.json` and `results/market-maker.json`.

## Hedging lab

Sell one made-up option. Hold **delta** shares, the amount that cancels out small price moves. Adjust it N times. The standard deviation of the final profit is the **hedging error**.

**Simulated prices first.** With the settings of [QuantLib's example](https://rkapl123.github.io/QLAnnotatedSource/d8/d8b/_discrete_hedging_8cpp-example.html) (one month, stock and strike 100, volatility 20%, interest 5%, 21 and 84 trades, 50,000 paths) we compare with Derman and Kamal's rule. It says that four times as many trades halve the error.

**Then real prices.** One day is too short for a one-month option. So the lab sells options that live one hour, one after another, at the current price. Volatility must be known to set the price and the delta. It is taken from the hour before, because nobody knows the next hour.

**Percent, not dollars.** Twenty stocks with different prices and volatilities can't be averaged in dollars. For an option at the money the rule becomes the same for all: error = 89% of the option's price / square root of N.

**Why the rule fails on real prices.** We run the same options again with the volatility that really came. That is peeking, so it explains and does not count as a result. With it, real prices follow the rule closely. So the extra error comes almost only from not knowing the volatility, and trading more often can't remove that.

**Costs** are a setting ($0.009 a share: half a one-cent spread plus a fee). Real spreads of the expensive stocks are wider, so their true costs are higher.

## Market maker

**Avellaneda and Stoikov's own simulation.** All six rows of their Tables 1 to 3, with their 1,000 paths and with 100,000. Three notes:

- Table 3 uses gamma = 1. Its caption says so, and only gamma = 1 gives the printed spread of 3.02.
- We get 3.03 for that spread. The paper seems to average over both ends of the day (201 quotes, not 200).
- Our spread of profits for the "symmetric" strategy is about 6% above the paper's for gamma 0.1 and 0.01. That is about 2.5 standard errors of the paper's 1,000 paths: inside our limit of 3, but in the same direction twice.

**On real days** their formulas need two numbers: volatility, and `k`, which says how fast fills get rarer when we quote further away. Both are learned from the same day's past only. The formulas have the same shape as LatencyEngine's `make_quotes` (a width, and a shift per share held), so we feed them into that unchanged function.

**Settings were chosen once and not tuned.** The goal is an honest picture, not a good one. Expect losses: the paper assumes random fills and no queue, while in real life others trade with us mostly when the price is about to move against us.

**Read the rebate column with care.** With our cost assumption all three strategies come out below zero or too close to it. If the exchange pays $0.002 a share for quotes, which only some firms get, the maker with a short delay comes out above zero on these days, but only under the `queue` rule. Under the `strict` rule it still loses. So the sign of the result depends on the fee and on the fill rule, over a handful of days, with nobody reacting to our orders. That is no evidence that it would make money.

**The signal hook.** `maker_ofi` moves the fair price by a prediction. Any callable that takes an event and the book and returns a price move fits, also a neural network. The simple signal counts shares added by buyers minus shares added by sellers at the best prices.
