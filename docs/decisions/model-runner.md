# The C++ model runner

## Problem

The price-move model (MLPLOB, a small neural network) is trained in Python. The backtester and the server are C++. We need the same decisions there, one market event at a time, and the time per prediction must not jump around.

## Options

| Option | Good | Bad |
|---|---|---|
| Call Python or link PyTorch | No new maths to check | Hundreds of megabytes, memory requests in every call, and answers whose last digits depend on the group size |
| ONNX Runtime, a ready-made model runner | Fast, well tested | A large dependency that hides the part we want to understand |
| **Our own layers, by hand** | A few hundred lines, no memory taken while running, the same bits every time | Only this one network. We must prove that it matches |

## Choice

Our own code in [`engine/include/qb/model/`](../../engine/include/qb/model/).

| File | Job |
|---|---|
| `container.hpp`, `model_file.hpp` | Read the file and refuse anything odd |
| `simd.hpp` | 16 floats at a time, with AVX2 or AVX-512 (CPU instructions that work on many numbers at once) |
| `linear.hpp` | The matrix kernel, where nearly all the time goes |
| `math.hpp`, `bilinear_norm.hpp` | GELU, the normalisations, softmax |
| `runner.hpp` | The network. Takes all its memory in the constructor |
| `predictor.hpp` | Market events in, chances out. Also the signal for the backtester |
| `reference.hpp` | The whole network again, slow and simple, for tests |

## The rule behind the matrix kernel

A linear layer adds up products. With floats, the order of the additions changes the last digits. So we fixed the order:

> Output `j` starts at its shift. Then input 0 times its weight is added, then input 1, and so on. Each step is one fused multiply-add: it multiplies and adds with a single rounding.

The kernel makes many outputs at once, for many rows at once (10 rows x 32 outputs with AVX-512, 6 x 16 with AVX2). It never splits one sum into parts. So the way we cut the work into tiles cannot show in the result.

**That is why a group of 1 and a group of 64 give the same bits.** A group only adds rows, and rows never share a sum. The normalisations and GELU also look at one row or one window at a time. PyTorch picks its matrix routine by the shape of the input, and the routines add in different orders. In our check it changed the last digits of nearly every window when we went from groups of 1 to groups of 64. The decisions stayed the same there, but [Optiver saw 2.5% of its backtest trades flip](https://www.optiver.com/in-exchange/batch-invariance-in-neural-network-backtests/) for this reason.

Because of the same rule, AVX2 and AVX-512, and gcc and clang, also agree on every bit. Only softmax uses `exp` from the system's maths library, which could differ on another system.

**Speed.** The weights lie in strips, in the order in which the kernel reads them. One strip stays in the fast cache while all rows pass over it. We did not cut the sums into shorter blocks, as big matrix libraries do: one strip of the largest layer is 197 KB and fits into the second cache.

## Keeping results when the window moves by one event

The next prediction shares all rows but one with the last. It is tempting to keep results from before. For this network that is not possible, for three reasons:

1. **The first layer rescales everything.** It subtracts each feature's average over the window and divides by its spread. One new row changes both, so every number in the window changes.
2. **The weights belong to a place, not to an event.** The time mixer has one weight for "17 events ago". After the next event, the same row is "18 events ago" and meets another weight.
3. **GELU is not a straight line.** Without it we could add the difference between old and new. With it, a sum of changes is not the change of the sum.

What can be kept is kept: the predictor stores the finished, scaled rows, so a new event scales one row, not the whole window. Networks that look at each row in the same way (convolutions, as in DeepLOB) can reuse most of their work. That is a real point against MLPLOB for live use.

## What it costs us

- PyTorch and we differ in the last digits. Equal decisions are tested. Equal bits cannot be had, because PyTorch does not promise an order.
- If two chances are almost equal, a difference in the last digits could flip the decision. In our checks it never did.
- A runner works in its own memory. Two threads need two runners.
- The kernel needs AVX2 (Intel from 2013, AMD from 2015). There is no version for ARM.
- A single row, as in the last layers, cannot fill a tile, so these run at about a quarter of the full speed. They are under 1% of the work.

## When it would be the wrong choice

If the network changed every week, or if we had ten kinds of networks. Then ONNX Runtime pays off.

## How to check it

- `test_model_linear`: every tile size against the plain loop, bit for bit.
- `test_model_math`: GELU against a double precision version on 280,000 values. The largest error is below 1.3e-7, or that times the size of the input for inputs above 1.
- `test_model_runner`: against the slow version and against PyTorch's answers, groups of 1, 7 and 64, AVX2 against AVX-512, one fixed number for the bits that every compiler must reach, and a counter on `malloc` that must not move.
- `test_model_predictor`: the predictor's windows against the rows that `qb_dataset` writes for training.
- `test_model_file` and `fuzz_qbm`: broken files.
- `scripts/bench_model.sh` repeats the comparison with PyTorch on 10,000 windows and measures the time.
