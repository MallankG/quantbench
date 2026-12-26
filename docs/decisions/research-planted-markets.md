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

"Helps" means: the average improvement is above zero on the explore days and on the check days, and the chance that the check result is real is at least 95% after counting the tries. A plain grid search follows this rule without any AI ([baseline.py](../../python/research/baseline.py)). It is what an assistant has to be compared with.

## What it costs us

- The link is strong. Real signals are far weaker, so a right answer here is the least we can ask for, not proof of skill.
- 95% also means that a worthless idea passes about one time in twenty when leaning on it costs nothing. Here it does cost something, because quotes that move lose their place in the queue.

## How to check it

[test_research_planted.py](../../python/tests/test_research_planted.py) measures the link from the messages alone, with a reader that knows nothing about the generator.
