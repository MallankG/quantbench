# Query engine: 2,048 rows at a time

## Problem

A day of 20 stocks is 38 million events. Going row by row, and asking for every row "which function, which column?", spends most of the time on the asking.

## Options

| Option | Good | Bad |
|---|---|---|
| One row at a time | Simple | The slow version in our tests works like this |
| One column at a time, whole table | Simple loops | The columns in between do not fit in the CPU's fast memory |
| Compile each query to machine code | Fastest loops | A compiler inside the program. Very hard to debug |
| **Batches of 2,048 rows** | Simple loops, and a batch stays in fast memory | Some bookkeeping between the steps |

## Choice

[engine.hpp](../../engine/include/qb/query/engine.hpp) cuts the work into units of one block (65,536 rows) of one stock. Inside a unit, each batch goes through the same steps:

1. **Skip.** The lowest and highest value of each column of a block are in the file's footer. A block that cannot match is never read. Rules also work for computed columns: the spread can be at most the highest ask minus the lowest bid.
2. **Decode** only the columns that are needed, and only when the first row needs them.
3. **Select.** Each condition writes a list of the rows that pass. The first one uses AVX2, which compares four values at once.
4. **Join.** For each selected trade, walk forward to the latest quote before it. Both sides are sorted, so nothing is searched twice.
5. **Add up.** Rows come in time order. So when the time bucket changes, the old groups are finished, and no hash table is needed inside a block. Within a bucket, rows are first sorted by group (count, then deal out), and each function then runs over one list at a time. Going row by row and jumping between groups took about twice as long, because the CPU had to wait for the last addition to the same group.

## Exact numbers

Prices and shares are added as 128-bit whole numbers and become dollars at the very end. For fractions (imbalance, standard deviation) the order of adding matters, so each block is added on its own and the blocks are combined in their order. That is why any number of threads gives the same bits.

## What it costs us

- A block is decoded completely, also when only one second of it is needed. In the race, most of the time of the needle question (q12) goes into decoding one block for a few hundred rows.
- Sorting the answer copies cells one by one. Fine for 1,000 rows, slow for a million.

## How to check it

[reference.hpp](../../engine/include/qb/query/reference.hpp) answers the same plans row by row with `std::map` and shares no code with the engine. `test_query_engine.cpp` compares both on 3,000 random plans over random data with tiny blocks, equal times, missing sides and empty tables, with 1, 3 and 4 threads. We broke the engine on purpose (wrong join, wrong block edge, wrong last quote, wrong order across stocks) to see that this test notices.
