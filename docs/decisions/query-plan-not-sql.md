# Query plan: typed JSON instead of SQL

## Problem

People, the website and an AI tool all ask the database questions. Every question must be checked before it runs, and a wrong name must give a helpful answer, not a crash or a guess.

## Options

| Option | Good | Bad |
|---|---|---|
| Full SQL | Everybody knows it | A parser and a planner are a project of their own. Hard to limit |
| Functions in C++ only | Fast to build | The website cannot use it |
| **A small plan in JSON, checked into typed structs** | Easy to check, show and limit | Less flexible: no nested questions, no comparing two columns |

## Choice

[plan.hpp](../../engine/include/qb/query/plan.hpp) turns JSON into a `Plan`. [schema.hpp](../../engine/include/qb/query/schema.hpp) is the one list of tables and columns: the checker, the engine and the website's dictionary all read it.

## Why

- **Nothing unknown gets through.** Unknown keys, columns, functions, days and stocks are refused, and the refusal lists what would have worked. A program that writes plans can correct itself.
- **Names never become paths.** Days and stocks are looked up in the list of what exists. The text from outside is not used after that.
- **Money is compared exactly.** "spread > 0.01" becomes "at least 101" in units of 1/10000 dollar before the scan starts. No row is ever compared as a rounded fraction.
- **Every list has a limit**: 64 KB of text, 16 conditions, 16 results, 1,000 rows.
- **The answer repeats the plan as it ran**, with all defaults written out. So a reader can see what was really asked.

## Traps that we decided on

| Trap | What we do |
|---|---|
| Nobody wants to buy, so there is no bid | The value is missing. It never matches a condition and never counts, so no spread of minus 187 dollars |
| "Volume" with or without auctions | With them. A note in the answer says so |
| Average spread | `avg` counts each quote once, `twavg` weighs it by time. A note says which one was used |
| A trade changes the quote | The as-of join takes the quote with a smaller `seq`, so never the one that the trade itself caused |

## What it costs us

Some questions need two plans and a little arithmetic afterwards.

## How to check it

`test_query_plan.cpp`: dozens of wrong plans, each with the refusal it must get, and 3,000 random plans that go to JSON and back. `fuzz_plan.cpp` feeds it any bytes.
