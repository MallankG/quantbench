# The race against Ray

## Problem

Is our coordinator any good? "It works" says little without something to compare with. [Ray](https://ray.io) is the well-known tool for sharing Python work over many machines.

## Choice

The same 500 backtests (100 settings on 5 stocks of 8 December 2025), with the same C++ program doing the work on both sides. Only the sharing out differs. Ray runs in the two ways that a Ray user would write it ([ray_side.py](../../python/cluster_race/ray_side.py)):

- **Plain tasks.** One task for each job, and Ray decides where it runs. This is the least code.
- **Actors.** One actor for each CPU, and a loop that gives each actor jobs for the data it already has. More code, less moving of data.

## Rules

1. **Equal answers first.** Every answer is compared with that of one machine. One difference, and no time is written.
2. **The same machines and network.** One computer plays five of them. Each has a network, a disk folder and one thread of its own, and [slow_net](../../engine/bench/slow_net.cpp) holds every packet back: 1,000 Mbit/s and 5 ms each way, then 100 Mbit/s and 50 ms.
3. **Ray's start is not counted,** because a Ray cluster normally runs all day. It takes several seconds here. Our time counts everything, from starting the programs to the finished file.
4. **What suits Ray stays on.** Data goes through its object store, which keeps one copy on each machine. We tried 2, 3 and 4 calls in reserve for each actor and gave it the best number for each network. Our workers find theirs by themselves.
5. **Turns.** Each round runs every variant once, and the order changes, so a slow phase of a shared computer hits all of them.

## Result

Four workers with one thread each, in seconds. ± is half of a 95% interval.

| | QuantBench | Ray, actors | Ray, plain tasks |
|---|---|---|---|
| 500 backtests, 1,000 Mbit/s and 5 ms | 13.9 ± 0.9 | 14.3 ± 0.8 | 20.2 ± 2.1 |
| 500 backtests, 100 Mbit/s and 50 ms | 19.0 ± 1.3 | 19.3 ± 0.6 | 40.5 ± 3.4 |
| 40 tiny backtests | 0.42 ± 0.03 | **0.37 ± 0.02** | 0.82 ± 0.05 |

- **Against Ray's actors it is a draw** on real work: the difference is smaller than the error. On the tiny jobs Ray is faster, but there our time includes starting the programs.
- **Plain tasks are clearly slower,** by 45%, and on the slow network they take more than twice as long. The likely reason: Ray starts a task where a CPU is free, so a machine keeps changing between stocks and loads them again.
- **What we can claim:** not that we are faster than Ray, but that a small program with the rules we need costs nothing in speed.
- **The race found a weakness of ours.** At first, a worker kept one job in reserve. On the slow network that took 33 seconds against Ray's 23. A worker now keeps more when it runs dry, and Ray also got a deeper reserve there.

## What we do not claim

- Ray does far more: any Python code, clusters that grow by themselves, training of models. We do one kind of job.
- No race with failures. Ray can repeat lost tasks too, and we did not compare how well.
- Five machines on one computer share its memory and its four CPUs. Real machines would not. Ray runs more helper programs than we do, and here they take time from the workers.
- One version (Ray 2.61.0), and no tuning by somebody who knows Ray well.

## How to run it

`pip install -r python/cluster_race/requirements.txt`, then as root `scripts/bench_cluster.sh /path/to/database`. It takes about an hour and a half on four CPUs with nothing else to do.
