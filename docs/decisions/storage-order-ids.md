# Order ids are stored by what they mean

## Problem

Nasdaq gives every new order a number that only grows. But orders are executed and deleted in any order, so the column jumps back and forth. With our ordinary codecs the two id columns take 36.8 bits per event. Prices, sizes, types and sides together take about 15.

## Options

| Option | Bits per event, both columns | Bad |
|---|---|---|
| Ordinary codecs, each column alone | 36.8 | Largest part of the file |
| Split into "new highest id" and "distance from the highest id" | about 28 | An old order can be 100 million ids back |
| **By meaning: new ids as steps, old ids as "the 12th newest order"** | 12.3 | Needs the event type to decode |
| Give every order our own small number | not measured | The real ids are gone, and we promised to lose nothing |

The second row was measured on 8 December with an early version of the codec.

## Choice

For each block we make three short lists ([order_ids.hpp](../../engine/include/qb/tickdb/order_ids.hpp)):

- **created:** the id of every new order (an add, or the new half of a replace), in order. They only grow, so the steps are small.
- **back:** for each event about an existing order, how many orders ago it was created. 0 means "before this block".
- **older:** for those from before this block, the distance from the newest id.

The event type already says which case a row is, so no extra bit is needed.

## Why

Most orders live for a very short time. The order that is deleted now was usually added a few hundred orders ago, which takes about 10 bits. On 8 December, 95 of 100 events about an existing order pointed to one from the same block.

## What it costs us

- `order_id` cannot be read alone: it needs `type`. `aux` needs both. The other eight columns are independent.
- It is the slowest column to decode, 4 to 8 times slower than `ts` or `price`, because each row depends on how many orders came before it. The first version had a branch per event type and the CPU guessed wrong all the time. The version without branches is about twice as fast. Few queries read order ids. The backtester does.
- In the race against FastPFor this one column decides the result: we need 11.7 bits and it needs 28.9, but it is about 8 times faster to unpack.

## How to check it

`qb_inspect DB 2025-12-09` prints the bytes per column. `test_tickdb_codec` has made-up days, and random numbers that no exchange would send: they must come back too.
