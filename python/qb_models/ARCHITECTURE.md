# MLPLOB, step by step

This page is the contract between `mlplob.py`, which trains the network, and the C++ runner, which repeats it. If one changes, the other must change too. The network is by Berti and Kasneci (2025), <https://arxiv.org/html/2502.15757v3>. The code is our own; layer sizes follow the authors' [MIT-licensed code](https://github.com/LeonardoBerti00/TLOB).

**In one sentence:** take the last T rows of the order book, put them on one scale, mix the numbers inside each row, then mix each number over time, a few times over, and end with three scores: up, flat, down.

Letters: `T` = `config.window` (rows, oldest first), `F` = `config.features`, `H` = `config.hidden`, `B` = `config.blocks`.

## Steps

All numbers are float32. A matrix `[a, b]` is stored row by row. A linear layer with weight `[out, in]` gives `y[o] = sum over i of weight[o, i] * x[i] + bias[o]`.

| # | Step | Shape after | Weights |
|---|---|---|---|
| 0 | Normalise: `(x - mean[f]) / std[f]`, from the file header | `[T, F]` | header |
| 1 | Window normalisation (below) | `[T, F]` | `bin.*` |
| 2 | Linear over features, then GELU | `[T, H]` | `embed` `[H, F]` |
| 3 | Block 0 to B-1: feature mixer on every row, then time mixer on every column | `[T, H]`, last block `[T/4, H/4]` | `feature_mix.b`, `time_mix.b` |
| 4 | Flatten row by row: position `t * (H/4) + h` | `[(T/4) * (H/4)]` | |
| 5 | Head: linear layers, GELU between them, none after the last | `[3]` | `head.i` |
| 6 | Softmax, when you need chances instead of scores | `[3]` | |

`T/4` and `H/4` are whole-number divisions.

### Step 1: window normalisation (`bin`)

It uses only this one window. Two versions are made and added:

- **Along time.** For each feature `f`: mean and standard deviation of its `T` values. `a[t, f] = (x[t, f] - mean) / sd * time_scale[f] + time_shift[f]`
- **Along features.** For each row `t`: mean and standard deviation of its `F` values. `b[t, f] = (x[t, f] - mean) / sd * feature_scale[t] + feature_shift[t]`
- Result: `time_weight * a + feature_weight * b`.

The standard deviation divides by **n - 1**, not n. If it is **below 0.0001, use 1 instead** (the floor is `STD_FLOOR` in the code). Both weights are stored after negative values were set to 0.

### Step 3: a mixer

A mixer works on one line of numbers. The feature mixer takes a row (length `H`), the time mixer takes a column (length `T`).

1. `y = widen(x)`, a linear layer
2. `y = GELU(y)`
3. `y = narrow(y)`, a linear layer
4. If the output is as long as the input: `y = y + x`
5. Layer normalisation: `(y - mean(y)) / sqrt(var(y) + 0.00001) * norm.weight + norm.bias`. Here the variance divides by **n**, and the small number goes **inside** the root.
6. `y = GELU(y)`

| Block | Feature mixer: in, middle, out | Time mixer: in, middle, out |
|---|---|---|
| all but the last | H, 4H, H | T, 4T, T |
| last | H, 2H, H/4 | T, 2T, T/4 |

The last block has no step 4, because its output is shorter. With `B = 1` there is only a last block.

### Step 5: the head

Start with `n = (T/4) * (H/4)`. While `n` is above 128, add a linear layer from `n` to `n/4` and GELU, and set `n = n/4`. Then one linear layer from `n` to 3.

GELU is the exact one: `0.5 * x * (1 + erf(x / sqrt(2)))`, not the tanh approximation.

## Names and shapes in the `.qbm` file

The tensors are stored in this order:

```
bin.time_scale [F]    bin.time_shift [F]    bin.feature_scale [T]    bin.feature_shift [T]
bin.time_weight [1]   bin.feature_weight [1]
embed.weight [H, F]   embed.bias [H]
for b in 0 .. B-1:
  feature_mix.b.widen.weight [mid, in]   .widen.bias [mid]   .narrow.weight [out, mid]   .narrow.bias [out]
                .norm.weight [out]       .norm.bias [out]
  time_mix.b.   (the same six)
head.i.weight [out, in]   head.i.bias [out]     for i in 0 .. number of head layers - 1
```

`config` is `{"window": T, "features": F, "hidden": H, "blocks": B}`. `labels` is `["up", "flat", "down"]`, in the order of the scores.

## Test vectors: `.qbv`

The same container with `QBV1` in front. Header: `{"model", "source", "starts": [...], "tensors": [...]}`.

- `rows [N, F]`: raw rows, **before** step 0
- `starts`: window `i` is `rows[starts[i] .. starts[i] + T - 1]`
- `logits [K, 3]`, `probs [K, 3]`: PyTorch's answers, one window at a time
- `step.bin [T, F]`, `step.embed [T, H]`, `step.block_0`: values in between for window 0, after step 1, step 2 (with its GELU), and block 0. They show which step differs when an answer is wrong.

Numbers differ in the last digits between CPUs, because additions happen in another order. Ask for the same decision (the largest of the three) and scores within a small tolerance, not for equal bits.

## Files here

| File | Trained on | For |
|---|---|---|
| `models/demo.qbm` | made-up days only | the public website, which has no Nasdaq data |
| `models/fi2010.qbm` | FI-2010, horizon 10 | checks of the runner against public data |

The models trained on Nasdaq days stay on the machine that made them (`/data/models/own-days`), next to the data.
