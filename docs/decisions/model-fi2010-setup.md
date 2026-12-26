# FI-2010: what we copied, and what we changed

FI-2010 is a public dataset: five Finnish stocks, ten days in June 2010, one row for every ten events. The score is macro F1: the F1 of "up", "flat" and "down", averaged.

## What the two sources do

| | LOBCAST (2023), 15 models re-run | Berti and Kasneci (2025), MLPLOB | Here |
|---|---|---|---|
| Version | z-score, no auctions | the same | the same |
| Split | days 1 to 7 train and validate, 8 to 10 test | the same files | the same |
| Validation | last 20% of the training rows | the same | the same |
| Distances, in events | 10, 20, 30, 50, 100 | 10, 20, 50, 100 | 10, 20, 30, 50, 100 |
| Inputs | 40 book columns | all 144 columns (book plus handcrafted) | 40 for DeepLOB, 144 for MLPLOB |
| Window | 100 rows for DeepLOB | 384 rows for MLPLOB | the same |
| Training | 5 seeds, 100 epochs for DeepLOB, groups of 32 | 10 epochs at most, groups of 32 | 1 seed, fewer steps (below) |

So our DeepLOB may be compared with LOBCAST's 71.4 average, and our MLPLOB with the 2025 paper. DeepLOB against MLPLOB is **not** a fair race between two network designs: MLPLOB also gets 104 more columns and a window almost four times as long.

## What we changed, because we have a CPU and no GPU

- **Training goes in rounds of random windows**: 32,768 of them, about a sixth of a pass over the data (65,536 for the small MLPLOB). After each round the validation part is scored. Neighbouring windows share all but one row, so skipping some of them loses less than it seems.
- **Stop** after 3 to 6 rounds without a better validation loss, or after 10 to 30 rounds. The exact numbers stand next to each score. The learning rate is halved after a round without progress (DeepLOB: after three).
- **Only one distance per network starts from random weights:** 10 events for MLPLOB, 100 for DeepLOB. The other distances begin with these weights and train on. This saves about two thirds of the time. It is not peeking, because the first weights saw only the training days too.
- **DeepLOB uses ordinary Adam at 0.001.** The original uses 0.01 with a very large epsilon of 1, which behaves like slow plain gradient descent and needs around a hundred passes. We cannot afford these.
- **16-bit numbers (bfloat16) in training, but only for MLPLOB.** This CPU has special instructions for them. The final score always uses 32-bit numbers.
- **The full test set is always scored**, all 139,000 windows or so, even though training sees a sample.

## Known weak points of the data, which we keep to stay comparable

- The files do not say where one stock ends and the next begins. A few windows run over these joins, in the sources and here.
- The label is smoothed over the horizon, so part of it can be seen in the input. That is one reason why the scores are higher for longer distances.
- The data is from 2010 and from Finland. A good score here says nothing about today's US market. LOBCAST found drops of 12 to 23 points on newer data.

## Two traps worth knowing

**Short numbers erase the spread.** DeepLOB reads scaled prices as they are, and there the best ask and the best bid differ only in the third digit. After rounding to bfloat16 they are **equal in 74% of the test rows**, and in none of them in 32 bits. So DeepLOB trains in 32 bits. MLPLOB does not have this problem, because its first layer spreads the values out before anything is rounded.

**A flat start.** At 10 events ahead, DeepLOB with random weights answered "flat" every time for 459,000 windows (seven rounds, in 32 bits), and shorter tries with two other learning rates looked the same. The code was not the cause: on 4,000 windows it learned them by heart, and at 100 events ahead it learned from the start. The prices of the five stocks lie far apart after scaling, about 1,000 times further than one price change, so the useful signal is tiny at first. The source trains for 100 passes, which gives the network time to find it. We cannot, so our DeepLOB learns 100 events ahead first and goes on from there.

**Softmax twice.** The public re-implementation of DeepLOB applies softmax inside the network, and the loss applies it again. That flattens the gradient and slows down learning. Ours returns plain scores.
