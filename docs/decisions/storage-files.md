# One folder per day, one file per table, written in one step

## Problem

A real day has 31 to 47 million messages for 20 stocks. A reader must never see half a day, even when the program that writes it dies. And writing must not need the whole day in memory.

## Options

| Option | Good | Bad |
|---|---|---|
| One file per column | A query opens only what it needs | 230 files a day for each 10 stocks, and each must be made safe |
| **One file per table, columns inside in blocks** | 3 files per stock. Each block of each column can still be read alone | The list of blocks has to be stored |
| Rename each file when it is done | Simple | A crash leaves some new files next to some old ones |
| **Build the day in a hidden folder, rename the folder** | The whole day changes in one step | Replacing a day needs a Linux call that swaps two folders |

## Choice

`<root>/<day>/<stock>/<table>.qbt`. A file holds blocks of 65,536 rows, one after the other, and ends with a footer. The footer has the column names and, for each block: lowest value, highest value, place, size and checksum. See [table_file.hpp](../../engine/include/qb/tickdb/table_file.hpp).

Writing a day ([day_writer.hpp](../../engine/include/qb/tickdb/day_writer.hpp)):

1. Take a lock for this day. The kernel drops it when the program dies.
2. Write blocks into `.2025-12-08.tmp` as they fill up.
3. Write the footers. Ask the disk to finish (`fsync`) for each file, then each folder. Without the folders, a file could survive a power cut and its name be gone.
4. Rename the folder. If the day exists already, `renameat2` with `RENAME_EXCHANGE` swaps old and new in a single step, and the old one is deleted.
5. `fsync` the database folder.

## Why

- **Footer at the end:** a full block goes to disk at once, and nothing is written twice. The writer holds at most one block per column: about 12 MB per stock, plus 32 MB for its order book.
- **65,536 rows:** one decoded column of one block is 512 KB, so a few of them fit in the 2 MB second-level cache.
- **A checksum per block, not per file:** a query checks only what it reads, and only the first time. We use CRC32C because the CPU has an instruction for it.

## What it costs us

- Rows cannot be added to a finished day. The live recorder keeps its own log and writes the day at the end.
- A swap needs a file system that can do it (ext4, XFS, Btrfs and tmpfs can). Others give an error, and the old day stays.
- `fsync` protects from a power cut only if the disk tells the truth. We tested killed programs, not pulled plugs.

## How to check it

`test_tickdb_database`: a writer is killed at 56 chosen moments (before or after a system call that changes the disk), among them all 40 around the rename. Each time the reader finds the complete old day or the complete new one. Another test flips single bits all over a file, and each one is noticed.
