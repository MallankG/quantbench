# Ask the tape: a plan, not SQL and not free text

## Problem

People want to type "which minute had the widest ACME spread?" and get a number they can trust. A language model is good at reading the question and bad at arithmetic. It also likes to answer when it should not.

## Options

| Option | Good | Bad |
|---|---|---|
| The model answers from its own head | Nothing to build | It invents numbers |
| The model writes SQL | It has seen a lot of SQL | We have no SQL engine. A wrong join still gives a number |
| The model writes Python | Can do everything | Can do everything, also harm. Nobody can check it at a glance |
| **The model fills in a small typed plan** | The engine checks every name. A person can read the plan in seconds | Some questions need two plans and a subtraction |

## Choice

Three tools behind MCP (Model Context Protocol, a standard way to give an AI tool access to a program), in [server.py](../../python/qb_mcp/server.py):

- `list_data`: days, stocks, columns, units, traps, and the **house rules** for loose words.
- `run_query`: hands the plan to the C++ engine and returns rows, row counts and the plan as run.
- `refuse`: says what is missing.

There is no language model and no key in this repository. One connects from outside.

## Why

- **The engine is the only judge of a plan.** The Python part does not check names itself. Two lists of names would drift apart one day.
- **House rules are written down.** "Volume" with or without the opening auction? "Average spread" per quote or by time? Both answers are numbers and both look fine. So the dictionary says which one we mean.
- **Refusing is a tool, not a sentence.** That makes it as easy as answering, and it can be counted.
- **At most 50 rows by default, and a note when rows were cut.** A model that reads 1,000 rows and adds them up itself makes mistakes. The note tells it to add up in the plan.

## What it costs us

- A plan cannot compare two columns, or take a percentage. The model has to do small sums on the results.
- The dictionary exists twice: here for models, in `schema.hpp` for the engine. A test compares names and units.

## How to check it

[test_mcp_ask.py](../../python/tests/test_mcp_ask.py) speaks to the server as a client does. The score on 100 questions comes from [python/ask_eval](../../python/ask_eval/README.md).
