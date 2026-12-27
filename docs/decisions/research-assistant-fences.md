# The research assistant: the limits are outside the assistant

## Problem

An assistant that can run backtests will find something that looks good, because something always does by luck. It may also look at the test days, forget to mention failures, or change the engine. Asking it nicely not to is no protection.

## Options

| Option | Good | Bad |
|---|---|---|
| Let it write and run code | Most ideas become possible | It can open any file, and nobody can say what was tried |
| Rules in the instructions | No work | A rule that can be ignored |
| **Four tools, with every rule in the program behind them** | The rules hold for any model | Only ideas that fit the approved settings |

## Choice

`list_settings`, `run_backtest`, `read_log`, `write_report`. The rules are in [lab.py](../../python/research/lab.py):

- **Approved settings only,** each with a range.
- **Days in three groups.** Explore days for looking around. Check days, which come later, to see if it still holds. Final days are closed. The real ones, 17 and 18 December 2025, are fixed in [days.py](../../python/research/days.py), so no settings file can open them. The check happens before any file is opened, and once more right before the engine is called.
- **Every try is on the log,** also refusals and crashes, with settings, reason, data version, code version and result.
- **The report gets its counts from the program.** The writer cannot leave out how many settings were tried.
- **One request at a time.** Runs wait for each other, also when two servers share a folder, so asking ten times at once does not get past the limit of runs.
- **After the report, nothing more runs.** No "one more try" once the answer is known.

### A log that shows edits

Each line holds the SHA-256 fingerprint of the line before it. Change one character and all later links break. The file is opened for appending only and locked while writing. The chain alone does not show lines cut off at the end, so the report notes the last fingerprint, and `verify --head` looks for it. Somebody who can rewrite both the log and the report can still cheat. This finds accidents and small lies, not a forger.

### Counting tries

The score is the **deflated Sharpe ratio** ([Bailey and Lopez de Prado](https://papers.ssrn.com/abstract=2460551)). The Sharpe ratio is average profit divided by how much profit swings. Deflated means: compared with the best that luck alone would give after this many tries.

- The number of tries comes from the log: different settings on the same group of days.
- We measure the improvement over the default settings minute by minute, not the profit itself. Both runs see the same market, so most of the noise cancels.
- Numbers are per minute and never scaled up to a year.

## What it costs us

- Settings that are nearly the same count as separate tries. That is a little too strict.
- The formula uses how much the tries differ from each other. One terrible setting makes the bar higher for the good ones.
- Few days can show a careful process, not a strategy that works.

## How to check it

[test_research_lab.py](../../python/tests/test_research_lab.py) asks for closed and unknown days in ten ways and checks that nothing was opened. [test_research_log.py](../../python/tests/test_research_log.py) flips bytes. [test_research_stats.py](../../python/tests/test_research_stats.py) repeats the example in the paper.
