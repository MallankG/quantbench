# The same digits on every machine

## Problem

Two machines compare their answers by fingerprint, and a fingerprint knows no "nearly". So a backtest must come out equal to the last bit on different processors. We checked early if it does, and it did not have to.

- **The C library looks at the processor.** glibc has several versions of `exp` and `log`, and picks one when the program starts. They round the last digit differently. The same program, with glibc told to act as on an older processor, gave other bits.
- **The compiler joins steps.** `a * b + c` can be rounded once or twice. gcc uses the joined form if the build is for a processor that has it, so a build for another processor gives other bits.

Most of these differences vanish when a price is rounded to a cent. Nine test backtests came out equal in spite of them. That makes it worse, not better: the error would show up rarely, in a large run, and look like broken hardware.

## Options

| Option | For | Against |
|---|---|---|
| Compare answers with a tolerance | No change to the maths | One other digit can move a quote by a cent, and then the whole day goes another way. No tolerance covers that |
| The same processor type everywhere | No code | Nobody can promise it, and rented machines change |
| A library with exactly rounded functions (CORE-MATH) | The best digits | One more dependency for three functions |
| Whole numbers everywhere | No rounding at all | The strategies' formulas would be hard to read |
| **Our own three functions, and no joined steps** | Small, and as fast as before | We must never call the library's version by accident |

## Choice

[portable_math.hpp](../../engine/include/qb/common/portable_math.hpp) has `exp`, `log` and `log1p` made of `+`, `-`, `*`, `/` and `fma`, which the standard (IEEE 754) rounds in one exact way. The error stays under 1.5 units in the last digit. The flag `-ffp-contract=off` stops the compiler from joining steps by itself, and applies to all our C++ code.

**A check at the door.** Before a worker gets its first job, it calculates 100,000 numbers and three short backtests. Their fingerprint is part of its version. If it differs from the coordinator's, the worker is sent away with a message that says so.

## What changed for the old results

Nothing that is published. The fingerprints of backtests on made-up and on real days are the same as before, and the 61 option prices agree to 12 digits. The backtester and the model runner are as fast as before, as far as a shared machine can tell.

## What it costs us

- Three functions of our own to look after.
- Studies outside of the sweep (hedging, queue value, order flow) still use the library's functions. They compare with a tolerance, not by fingerprint.
- We could test real differences only by telling glibc and the compiler to act like an older processor. An ARM machine was never tried, and the engine does not run there anyway.

## How to check it

- `test_portable_math`: the error against a more exact type, the edges, and a fingerprint of the bits that is written down in the test. gcc and clang must both give it.
- `ClusterRun.AnOlderProcessorGivesTheSameAnswers` runs a worker that glibc believes to be on an old processor. With the library's functions, the coordinator would refuse it.
