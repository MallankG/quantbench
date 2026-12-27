# Testing the research assistant on markets with a known truth

## Problem

On real days nobody knows if an idea truly works. So a report cannot be marked right or wrong.

## Choice

We make markets where we planted the answer ([planted.py](../../python/research/planted.py)). There is one number, the **link**: the chance that a price move goes the way of the order flow just before it. 50% means the flow says nothing. We use 80% where it is meant to work.

| Truth | Link on explore days | Link on check days | Right verdict |
|---|---|---|---|
| Good idea | 80% | 80% | helps |
| Bad idea | 50% | 50% | does not help |
| Fake signal | 80% | 50% | does not help |

The feature is order flow imbalance: are buyers or sellers adding more shares at the best price? It is switched off in the strategy, and the assistant gets it as an idea in words. The words are the same for all three truths.

Taking out a known good feature and asking for it back is a test [Man Group ran on its own agent](https://www.man.com/insights/alphatrend-agentic-research-workflows). A signal that lives in the early days only is the case that [Hard to Fool](https://arxiv.org/pdf/2611.06607) warns about: found in one period, refuted in the next.

The made-up days are Nasdaq messages, so they run through the real parser, database and backtester. Only the prices are invented.

## The rule, fixed before the first run

"Helps" means: the average improvement is above zero on the explore days and on the check days, and the deflated Sharpe score of the check result is at least 95%: pure luck, with as many tries, would do worse at least 95 times in 100. A plain grid search follows this rule without any AI ([baseline.py](../../python/research/baseline.py)). It is what an assistant has to be compared with.

## Is the planted truth really the truth?

"The flow predicts the next move" and "using it earns more" are not the same thing. So we measured it on 60 other markets, 20 for each truth, with the grid search. None of them is one of the six studies.

| Truth | Improvement on a check day, after costs | Grid search right |
|---|---|---|
| Good idea | +370 dollars, give or take 30 | 20 of 20 |
| Bad idea | -122 dollars, give or take 18 | 20 of 20 |
| Fake signal | -131 dollars, give or take 22 | 20 of 20 |

20 of 20 still leaves room: the 95% interval goes down to 84%.

**A language model then took the six studies**, each in a fresh conversation, with the four tools only. It judged 5 of 6 right. The miss was a bad idea: it wrote "unclear", because one of three check days carried 89% of the gain. The fixed rule said "does not help" on the same log. Six studies are few. They show that the fences work and that a careful report is possible, not how good the model is.

**What went wrong first.** Two early versions of these markets had the wrong truth, and this check is what showed it.

1. With 12 price moves a minute the good idea earned almost nothing. The strategy lost more by giving up its place in the queue. We went to 30 moves a minute.
2. The backtester's default fee changed from a payment to a cost. Then the bad idea looked good, because trading less often saved fees. The fees are now fixed in [studies.py](../../python/research/studies.py), and the assistant is told what they are.

Both changes were made before any assistant saw a study.

## What it costs us

- The link is strong. Real signals are far weaker, so a right answer here is the least we can ask for, not proof of skill. The plain grid search gets all of them right, so an assistant can match it here but not beat it.
- 95% also means that a worthless idea passes about one time in twenty when leaning on it costs nothing. Here it does cost something, because quotes that move lose their place in the queue.

## How to check it

[test_research_planted.py](../../python/tests/test_research_planted.py) measures the link from the messages alone, with a reader that knows nothing about the generator.
