# What a model sees, and what it must guess

## Problem

A model needs rows of numbers and a right answer for each. Both can be chosen badly: rows that depend on the price level stop working when the price moves, and a careless answer lets the future leak in.

## Choices

**A row for every ten changes of the book, not every second.** A busy minute of INTC has thousands of changes and a quiet one has a few. Counting events gives both the same weight. FI-2010 does the same. The cost: "50 rows ahead" is under half a minute for one stock and some minutes for another.

**Prices as distances from the mid price, in cents.** The papers use the price itself, scaled by its average. Our days are few, and a stock can trade a dollar higher on the test day than on any training day. Distances do not have this problem. The way the price moved stays visible in its own column, `mid_change`.

**Sizes and flows are squashed.** They go through `asinh(shares / 100)`, which is close to the number itself when it is small and close to its logarithm when it is large. Otherwise one huge order hides everything else.

**The answer** follows the public code of the 2025 paper: average mid price of the ten rows around the horizon, against the average of the last ten rows. Up if the change is above a threshold, down if below minus the threshold. The threshold is half the average size of a change on the **training** days, per stock. That gives three classes of similar size.

**Windows never cross from one day into the next,** and a row whose future lies outside the day has no answer and is left out.

**10:00 to 15:30,** as in the order flow study, so that the auctions and their noise stay out.

## One file for training and for live use

[flow_rows.hpp](../../engine/include/qb/flow/flow_rows.hpp) makes the rows in both cases. If Python made its own rows for training, the two versions could drift apart, and the model would see strange input in production without any error message.

## How to check it

`FlowRows.ByHand` and `FlowRows.LaterEventsNeverChangeEarlierRows` in [test_flow_rows.cpp](../../engine/tests/test_flow_rows.cpp), and `test_smooth_change_against_a_slow_loop` and `test_windows_stay_inside_one_day` in [test_models_own_days.py](../../python/tests/test_models_own_days.py).
