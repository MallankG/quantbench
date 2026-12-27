# Memory-mapped files, not io_uring

## Problem

A query needs blocks from disk. Which way to ask Linux for them is fastest, and is it worth its code?

## Options

| Option | Good | Bad |
|---|---|---|
| **Memory-mapped (`mmap`)** | A block is just a pointer. The kernel keeps the pages, and all threads and programs share them | Little say over when the disk is read. A read error becomes a signal, not an error code |
| Ordinary reads (`pread`) | Clear errors | Every byte is copied once more |
| `io_uring` | Many reads under way at once, with one system call | About 100 lines of ring buffers, and our own memory for the pages. Some hosts switch it off |

## Choice

Memory-mapped. [table.hpp](../../engine/include/qb/tickdb/table.hpp) maps the whole file and reads the footer.

## Why

[bench_tickdb_io.cpp](../../engine/bench/bench_tickdb_io.cpp) reads a whole real day in four ways and calculates the checksum of every byte. The numbers are in `results/database-io.json`. What we saw in our runs on a shared virtual machine:

- **From memory**, mapped files were the fastest each time, because nothing is copied. `io_uring` was 25 to 40% slower.
- **From disk** there was no clear winner. `io_uring` with 32 reads at a time was 42% faster than mapped files in one run, 5% faster in the next, then 7% slower, then 6% faster, and 31% faster in the last run, on a disk that was slow that day for all.
- **Unpacking is slower than both.** One core reads a full event scan at a few hundred MB of packed bytes per second, and the disk gives about 1 GB per second. A faster disk read would not make a query on one core faster.

People come back to the same days, so most reads are from memory. There the simplest way is also the fastest.

## What it costs us

- The first query on a cold day leaves some disk speed unused when many cores work on it.
- If somebody cuts a table file short while it is mapped, the program dies with a bus error. Our own writer never changes a file that has its name: it swaps folders.

## How to check it

`scripts/bench_tickdb.sh DB CUTS_DIR`. "From disk" means that our files were dropped from the page cache first, and the program checks that they are gone. The machine below ours may still remember them, so this is not the speed of a bare disk.
