# Every gold answer is worked out twice

## Problem

A test is only as good as its answers. In BIRD, a well-known test for turning questions into database queries, [52.8% of the checked examples had errors](https://arxiv.org/html/2601.08778v3). With wrong answers in the test, a right model looks wrong.

## Options

| Option | Good | Bad |
|---|---|---|
| Write one plan per question | Fast | A misread question goes unnoticed |
| Write the plan twice | Finds slips | Both plans use the same engine and the same traps |
| **One plan, and one plain Python program over the raw events** | Finds slips, misread questions, and bugs in the engine | Slow, and a lot more code |

## Choice

- First way: [gold_a.py](../../python/ask_eval/gold_a.py), plans for the C++ engine.
- Second way: [gold_b.py](../../python/ask_eval/gold_b.py) on [tape.py](../../python/ask_eval/tape.py). It rebuilds the order book, quotes and trades from the raw events and shares no code with the engine.
- [build.py](../../python/ask_eval/build.py) runs both and writes nothing while they differ.

Every disagreement is in [DISAGREEMENTS.md](../../python/ask_eval/DISAGREEMENTS.md).

## Why

The two ways can still make the same mistake in reading a question, because the same project wrote both. They cannot easily make the same mistake in calculating. That is why the README of that folder asks the owner to read the questions.

## What it costs us

About 450 extra lines. Each new question needs two answers.

## How to check it

Change any number in `gold_a.py` and run `build.py`: it names the question.
