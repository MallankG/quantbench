# When does the neural network stay?

## Problem

A bigger model nearly always looks better somewhere. If we choose the test after seeing the scores, we can prove anything. So the rule had to be written down, in words and in code, before the test days were opened.

## Rule

Two models get the same rows and the same question: will the price be higher, lower or about the same, a set number of rows from now?

- **The straight line:** logistic regression on summed order flow and on who waits at the best prices. One per stock.
- **The network:** a small MLPLOB. One for all five stocks, because one stock alone has too few rows. Each stock keeps its own scale.

Each model speaks up only on its most certain tenth of the rows. The cut for "certain" is set on 16 December. One signal earns the price move in the predicted direction, minus half the spread, because getting in costs that much. The network stays only if both are true, averaged over the five stocks and counted in half spreads:

1. On **each** test day, 17 and 18 December, one signal of the network earns more after costs than one signal of the straight line.
2. Over both test days together, one signal of the network earns more than zero after costs.

Otherwise it is dropped. The code is `verdict` in [own_days.py](../../python/qb_models/own_days.py).

## How the days are used

| Days | Used for |
|---|---|
| 8 to 12 December | Fitting weights, the scale of each input, and the threshold between "flat" and "moved" |
| 16 December | Stopping the training, choosing the distance (10, 50 or 100 rows), setting the cut |
| 17 and 18 December | One test. The programs refuse to open them without `--final`, and a second run needs a reason, which is kept in `FINAL_RUN.json` |

`frozen.json` holds every choice and the SHA-256 (a fingerprint) of each model file. The final run stops if a file changed.

## Why F1 alone does not decide

F1 counts how often the class was right. It says nothing about money, for three reasons:

- **The label is smoothed.** It compares the average of ten future prices with the average of the last ten. When the price has just jumped, part of the "future" move is already over. The model can see it, but nobody can trade it. The cost check uses the real mid price at the moment of the prediction.
- **Small moves count as much as big ones.**
- **The spread** is often larger than the predicted move.

## What came out

**The network is dropped.** On both test days one signal of the network earned a little less after costs than one of the straight line (0.006 and 0.035 half spreads less). And neither makes money: both lose about 0.7 half spreads per signal, because the price moves less than it costs to get in. The network also had the lower F1 (35.5 against 36.5).

The numbers are in `results/own-days.json`. The test ran once, on 27 December 2026.

## What it costs us

- Two test days give no real error bar. The rule asks for a win on both days, which a coin would manage one time in four. So "keep" would be weak evidence, and we say so.
- We charge only half a spread. Getting out again, fees and delay cost more. A model that fails here fails in reality too. A model that passes has not proven anything yet.

## How to check it

`test_verdict`, `test_after_costs_by_hand` and `test_final_run_needs_a_reason_the_second_time` in [test_models_own_days.py](../../python/tests/test_models_own_days.py).
