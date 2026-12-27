# Options pricer: which method, and why

## Problem

An option is the right to buy (a call) or sell (a put) a stock at a fixed price, the **strike**, until a set date. A **European** option can be used only on that date. An **American** one can be used on any day before it too. US single-stock options are American, and for those no exact formula exists. We want prices, their sensitivities (the **Greeks**), and a way to know how wrong each number may be.

## Choice

Five methods, one call: `qb::price_all` in [price_all.hpp](../../engine/include/qb/pricer/price_all.hpp). Each checks the others.

| Method | File | Used for | Weak at |
|---|---|---|---|
| Black-Scholes formula | `black_scholes.hpp` | European options, and the truth in tests | Early use |
| Binomial tree | `tree.hpp` | A quick American price | Many digits: twice the steps halve the error, at four times the work |
| Finite differences | `grid.hpp` | The reference for American options | More than two or three stocks |
| Monte Carlo | `monte_carlo.hpp` | Payoffs that depend on the whole path | One more digit needs 100 times the paths |
| Longstaff-Schwartz | `longstaff_schwartz.hpp` | Early use, and later many stocks | Random error, and a small downward bias |

## Main choices inside

**Tree: Leisen-Reimer, not only Cox-Ross-Rubinstein.** The classic tree's error jumps around, because the strike falls at a different place between the last nodes for each step count. Leisen-Reimer bends the tree so that the strike is always in the middle. For European options the error then falls four times when steps double. For American options it still only halves, because the best day for early use falls between steps. The classic tree stays in the code for comparison.

**Grid: spaced in ln(stock), and only puts are solved.** The first version was spaced in dollars. It matched every published price, and was wrong by dollars at 200% volatility, because it had too few nodes at low prices. Random and extreme inputs found that, not the published cases. Calls are turned into puts by swapping stock and cash, because a put's value has a ceiling and a call's does not.

**Early use on the grid: Brennan-Schwartz, not PSOR.** PSOR repeats a sweep until the numbers settle. Brennan-Schwartz gets the exact answer of the same step in one sweep. It needs the "use it now" region to be one range at one end. That is true for plain puts with rates of zero or more, so negative rates are refused.

**Four calm steps at the start, not two.** Crank-Nicolson, the usual second-order time step, lets the corner in the payoff ring. The usual fix is two fully implicit steps first. With our very short first steps two were not enough: prices looked perfect, but gamma at the strike was 4% wrong. Four fixed it. A test holds gamma to 3e-5.

**Longstaff-Schwartz: paths drawn backwards.** The method walks back from the end date. Storing 100,000 paths over 50 dates needs 40 MB. We draw the end first and fill in earlier dates as we go (a **Brownian bridge**). The paths follow the same law, and memory no longer grows with the number of dates. The curve fit uses Householder reflections instead of the textbook normal equations, which lose about twice as many digits when the curves look alike.

**Calls are simulated as puts where that matters.** The curves of Longstaff and Schwartz go flat where the stock is far above the strike, and that is where a call pays. For a call with a 10% dividend and 100% volatility, 30.4 came out instead of 34.5. So we price the put with stock and cash swapped, as the grid does. For European options over a long time at a very high volatility (more than 2.5 standard deviations), almost all of the stock's average value lies in paths that are never drawn. The simulation then said "0, error 0" for a call worth 100. There we simulate the put, which cannot pay more than the strike, and add the known difference. If no path pays at all, the answer shows no error.

**The tree is the reference when the drift is huge.** If interest moves the stock more than 8 deviations (1% volatility and 30% interest over ten years), the grid smears the corner of the payoff and can be wrong by dollars. The tree moves along with the drift.

**Greeks from a tape.** The code records each step of a calculation, then walks back once and gets the slope for every input. Nudging needs two more prices per input and a well-chosen nudge size. The tape cannot give a simulation's gamma, because the payoff's slope jumps at the strike. There we weight each path instead (the **likelihood ratio** method).

**SIMD lists.** One AVX2 instruction works on four numbers. The standard `exp`, `log` and `erfc` take one, so `batch.hpp` has its own. `exp` and `log` are plain series, and the normal distribution is Hart's published formula.

## What it costs us

- The exact rule "usable 50 times a year" and "usable at any moment" differ by up to 0.9 cents on the paper's options. The paper's table uses the first. Read the note next to a price before you compare.
- The tape records every step. For one short formula that costs as much as nudging all five inputs, so there the tape only wins on exactness. In a 50-date simulation drawing the random numbers dominates, and the tape is about five times faster than nudging. The measured numbers are in `results/option-speed.json`.
- The SIMD normal distribution keeps 15 digits after the decimal point, but only about 8 digits of its own value far out in the tail.
- Volatility, interest and dividend are constant. Real markets have a different volatility at each strike, and pay dividends on set days.

## When it would be the wrong choice

- **Options on several stocks at once:** a grid needs one dimension per stock and becomes too big at about four. Use Longstaff-Schwartz.
- **Quoting thousands of American options live:** use a method made for that, such as Andersen, Lake and Offengenden's, which QuantLib has. It is built for speed and many digits on exactly this problem.
- **Negative rates:** the early-use region can split in two. Use a penalty method or PSOR.
- **Payoffs with a jump** (such as "100 dollars if above the strike"): slopes from the tape are wrong there. Smooth the payoff or use the likelihood ratio.

## How to check it

- `tests/test_pricer_*.cpp`: published numbers, put-call parity, order of convergence, honest error ranges over 400 seeds, limits on random options, tape against nudging, SIMD against scalar.
- `scripts/check_quantlib.py`: 200 random options against QuantLib.
- `scripts/bench_pricer.sh`: writes `results/option-prices.json`, `results/option-speed.json` and the points of the speed chart.

**One finding.** BENCHOP's published American put values are 0.00002 to 0.00006 dollars below ours. QuantLib's high-precision engine agrees with ours. The gap is at least ten times smaller than the error BENCHOP allows, so ours passes its test.
