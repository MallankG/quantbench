# Recorder: a log first, the database at the end of the day

## Problem

The live feed comes once. If the program that records it dies, or the disk is slow, the messages do not wait. We want to know exactly which messages are safe, and get the others back.

Writing the database directly would not work. It is built for reading: compressed blocks of 65,536 rows, one file per column table and stock. A crash in the middle of a block would lose the whole block.

## Options

| Option | Survives `kill -9` | Survives a power failure | Cost |
|---|---|---|---|
| Keep the day in memory, write at the end | No | No | None |
| `write()` each message | Yes | No | One system call per message |
| `write()` and flush each message | Yes | Yes | Waits for the disk each time, so it cannot keep up with a busy feed |
| **Log, flushed in groups** | Yes | Yes, up to the last flush | One flush for thousands of messages |
| A second machine | Yes | Yes | Another machine, and code to compare the two |

## Choice

A **write-ahead log**: a file that only grows, written before anything else is done with the data. The code is in [wal_format.hpp](../../engine/include/qb/recorder/wal_format.hpp) and [wal_log.hpp](../../engine/include/qb/recorder/wal_log.hpp).

- **Record:** checksum (CRC32C), length, kind, message number, and the message exactly as it was on the wire.
- **Files:** a new one ("segment") every 256 MB, named after its first message. One folder for each run of the exchange, because every run counts from 1 again.
- **Group commit:** one flush (`fdatasync`) for all messages of the last 10 ms, or for 100,000 messages, whichever comes first. Both are settings.
- **The promise:** a message counts as *logged* only after the flush that covers it has returned. A crash loses at most what arrived since the last flush, and nothing that was reported as logged.

After a restart the recorder reads the log and stops at the first record that is torn, damaged or out of order. It cuts the file there and keeps the cut part in a `.cut` file. The last good number plus one is where it goes on. Everything after that is simply missing, so it asks the exchange for it, the same way as for a lost packet.

So there is one repair path, not four. A lost packet, a full queue, a disk error and a crash all end in the same place: "the next number I need is N".

## Never slow the feed

Two threads. The **receive thread** copies messages into a lock-free queue and does nothing else. The **writer thread** does the disk. A flush can take milliseconds, and in that time the queue fills instead of the network buffer.

If the queue is full, the receive thread drops the message, counts it and remembers its number. Once half the queue is free, it goes back to that number and asks the exchange for everything since then. It never waits, and it never drops something without knowing.

## After a disk error

We do not try the flush again. When `fdatasync` fails, Linux may already have thrown the unwritten pages away, and a second call can report success. They still look fine to a reader, because Linux keeps showing them from memory. So the recorder stops writing, tells Linux to forget the file's pages, opens the log again, sees what is really on the disk, and fetches the rest.

## End of the day

`qb_record end-day` turns the log into database files. Then it reads the database back and compares every event with the log, in order. `--delete-log=1` runs that comparison once more and deletes the log only if all of this is true: they are equal, every message could be read, and the exchange said that it closed.

## What it costs us

- The log takes 16 bytes more than each message, and stays until the end of the day. Then the day exists twice for a while.
- A restart reads the whole log. That takes longer in the afternoon than in the morning.
- Up to 10 ms of messages are not safe at any moment. They can be fetched again only while the exchange still runs and remembers them.
- If the exchange closes while the recorder is down, the recorder never hears that the day is over. The log then stays "open", and a person has to decide.
- On one machine, one more listener means that the kernel copies each packet once more, and the sender pays for that copy.

## When it would be the wrong choice

If losing 10 ms were not acceptable and the exchange could not send messages again. Then you need two recorders on two machines.

## How to check it

- `engine/scripts/record_demo.sh BUILD`: the real exchange, random traders, `kill -9` in the middle. At the end it works out from the exchange's own journal what the feed must have been, and compares that with the log byte by byte.
- `test_recorder_log`: cuts the log at every byte of the last records, flips bits, and plays a power failure by keeping only the bytes that were flushed.
- `test_recorder_live`: kills the recorder 120 times, loses packets on both feeds, fills the queue, and fills the disk.
- `scripts/bench_recorder.sh BUILD`: 1,000 kills, and all the numbers in `results/recorder.json`.
