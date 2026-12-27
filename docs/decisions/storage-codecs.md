# Our own compression: patched bit-packing, chosen per block

## Problem

An event is 10 numbers of 64 bits: 80 bytes. The numbers are small or repeat, so most of those bits are zero. A general tool such as zstd finds that out for itself, byte by byte. We know what a price and a time look like.

## Options

| Option | Good | Bad |
|---|---|---|
| zstd on the raw file | Nothing to write | A query must unpack all of it and rebuild the order book |
| zstd on our columns | Finds any pattern | Slow to unpack, and we could not explain how it works |
| FastPFor, an open-source library | Fast and well tested | 32-bit numbers only. No steps, no lowest value, no cents |
| **Our own codecs** | Fit 64-bit columns, small enough to explain | We must prove that they are right |

## Choice

Six ways to store a block ([codec.hpp](../../engine/include/qb/tickdb/codec.hpp)). The writer calculates the size of each and takes the smallest. A slower one must save at least 1/32.

| Way | For example |
|---|---|
| Constant | `code`, almost always 0 |
| Packed: distance from the lowest of 256 values | `bid_qty` |
| Delta: the same on the steps between values | `seq`, `ts`, `bid` |
| Dictionary: a list of values, most frequent first | `type`, `qty` |
| Sparse: one bit per row for "not 0", then the rest | `price`, which is 0 for a delete |
| Plain | random numbers |

Prices also try steps of one cent, which saves more than 6 bits.

**Bit-packing** stores a number in as many bits as it needs. We cut a block into 256 pieces of 256 values, and each piece has its own width. One time gap of a second would make its whole piece wide, so large values are **patched**: the lowest bits stay in place, and the upper bits go to a small list behind the piece.

AVX2 instructions work on eight 32-bit numbers at once, so eight neighbours are always unpacked together. See the picture at the top of [bitpack.hpp](../../engine/include/qb/tickdb/bitpack.hpp).

## What we tried and dropped

- **First version of the patches:** each large value was stored whole, in whole bytes. The race showed that FastPFor needed 22.1 bits for a time step and we needed 25.5. Storing only the missing upper bits, without gaps, brought it to 20.9. The whole day got 18% smaller.
- **One unrolled function per width**, as FastPFor does. It was 5% faster in a quick test, and added 7 seconds to every compilation. Most of the time goes into writing 64-bit results.
- **Pieces of 128 or 64 values** instead of 256: 1 to 4% smaller time steps, but twice or four times the headers, and six of the ten event columns did not get smaller.

## What the race says

On six real columns of 9 December ([race_fastpfor.cpp](../../engine/race/race_fastpfor.cpp)):

- **Same 32-bit numbers for both:** ours is about 10% smaller than FastPFor's best patched codec, and a quarter to 30% slower to unpack to 64 bits. Its loops for each width and its patches are better tuned than ours. Its simplest codec, SIMD-BP128, unpacks faster than both and is 30% larger than ours.
- **Whole job, from disk to a 64-bit column:** ours is 41% smaller, because it knows cents, zeros and order ids. It is about half as fast, almost only because of order ids.
- **zstd on our columns:** 37 to 45% larger than ours, and more than 5 times slower to unpack.

## What it costs us

- Time steps are still the largest column. They are close to random, so there is little left to find.
- `type` and `price` both know that a row is a delete, and both pay for it. Leaving that out would save about 3 bits per event, but then no column could be read alone.
- The writer tries everything, so writing is much slower than reading.

## How to check it

- `test_tickdb_codec`: a slow scalar version defines the format. The SIMD version must give the same bytes, for 27 kinds of blocks, among them the lowest and highest 64-bit numbers in turn.
- `test_tickdb_fuzz` damages blocks at random. The decoder may refuse, but must never read or write outside its memory. Run it with `-DQB_SANITIZE=address,undefined`.
- `scripts/bench_tickdb.sh` runs the race. The results are in `results/compression.json`.
