# Distributed runs: borrowed jobs, counted once

## Problem

A sweep tries many settings on many days. Each backtest is independent, so several machines can share the work. But machines die, freeze and slow down, messages get lost, and still the final file must be the one that a single machine would have written.

## Options

| Option | For | Against |
|---|---|---|
| Split the list by hand, one part per machine | No code | A dead or slow machine leaves a hole, and somebody has to notice |
| A job queue (Redis, RabbitMQ) and a database | Well tested | Two more servers to run, and the hard part, counting once, is still ours |
| [Ray](https://ray.io) | Does this and much more | A large system in Python. We [race against it](distributed-race.md) |
| Several coordinators that vote (Raft) | No single machine can stop the run | Much code for a run that takes minutes and can simply go on after a restart |
| **One coordinator with a log, and workers that borrow** | Small, and every rule can be tested | If the coordinator's machine is gone for good, so is the run |

## Choice

One coordinator, any number of workers, and one kind of message ([messages.hpp](../../engine/include/qb/cluster/messages.hpp)). A worker says everything at once: I am alive, this is finished, this is what I hold, I have room for this many more. So only one thing can get lost, and there is one repair: say it again.

- **Borrowed, not given.** A worker that is silent for five seconds counts as dead, and its jobs go back. It speaks at least four times in that time.
- **Counted once.** The name of a job is the fingerprint of its settings, its data and the code version. The first answer is stored under that name. If a second one comes, it must be the same text. If it differs, one of two machines calculates wrong and nobody knows which, so the job ends with an error and has no result.
- **Safe before confirmed.** The coordinator writes an answer to the [recorder's log](recorder-log.md), waits for the disk, and only then says "I have it". A worker repeats its answer until it hears that. Kill the coordinator at any moment, and either the log has the answer or the worker still does.
- **Slow workers.** When nothing waits any more, idle workers get copies of jobs that others still work on. The first answer wins and the others are told to drop theirs. No clever guess about who is "slow" is needed, because counting once makes copies harmless.
- **A reserve that fits the network.** A worker holds one job more than it can run, so that it does not wait for the network. If it runs dry anyway, it keeps one more from then on. The race against Ray showed that this was needed: with a fixed reserve of one, workers on a slow network waited for more than a third of the time.
- **Data stays put.** A worker gets jobs for the stock and day in its memory first, then for others it had. Only then does it move to the stock and day with the most work left for each worker on it. The data comes from the coordinator, is checked by its fingerprint and stays on the worker's disk.

The rules live in [job_book.hpp](../../engine/include/qb/cluster/job_book.hpp), which has no clock, no network and no disk of its own. So a test can play years of bad luck in a second and repeat them.

## When it pays off

**Only on large runs.** A worker has to start, prove that it calculates like the others, and fetch its data. For a few hundred small jobs one machine is done before that. Below are real numbers. All workers ran on one computer with 4 CPUs, each with one thread, on a network that was slowed on purpose. So they show what the sharing out costs. How much three real machines bring was not measured, because none were rented.

| Work | One program | Four workers, one thread each |
|---|---|---|
| 40 tiny backtests | **0.24 s** with 4 threads | 0.42 s |
| 500 backtests on 5 stocks | 13.3 s with 4 threads, 48.7 s with one | 13.9 s |
| 10,000 backtests: 100 settings, 20 stocks, 5 days | 18.1 minutes with 4 threads | 16.9 minutes |

- **Compared with one thread,** 1, 2 and 4 workers are 0.97, 1.91 and 3.51 times as fast (± 0.38 for four). Four threads without any network reach 3.65 times on this computer.
- **In the long run the workers win by 6%, and that is not the network's merit.** The one program loads a stock and day with one thread while the others wait, a hundred times. The workers load side by side. Both numbers are from a single run.
- **The plan's estimate was too low.** It said about 13 minutes on one machine and about 5 on three. One machine took 18. Three like it would need 6 to 7 minutes if they share the work as well as these workers do. That is a calculation, not a measurement.
- **A worker that freezes** after 4 of 14 seconds makes the 500 backtests take 16.1 seconds.

We also left out splitting one database question over several machines. Counting 38 million rows takes about 52 ms on one computer, so a network would only slow it down.

## What it costs us

- **One coordinator.** While it is down, workers wait up to a minute and then give up. If its disk is lost, the run starts from the beginning.
- **Double work at the end.** Copies cost time that would otherwise be idle. The machine cannot be used for something else then.
- **Trust.** There is no password between the machines. See [SECURITY.md](../SECURITY.md).
- **A wrong answer from a single worker is not noticed,** unless a second worker happens to do the same job. The check at the door catches a machine that calculates differently, not one with broken memory.
- **A new commit means new names,** so old answers are not used again, even if the change was only a comment.

## When it would be the wrong choice

If a run took days, losing the coordinator's machine would hurt, and then a second one with a copy of the log is worth its code. If jobs took milliseconds, the messages would cost more than the work, and jobs should travel in groups.

## How to check it

- `test_cluster_book`: every rule by hand, then thousands of random runs with lost, late and doubled messages, dead workers and coordinator crashes. Eight rules were broken on purpose, one at a time, and each time a test failed.
- `test_cluster_run`: the real programs. The final file must have the same bytes as the file of one machine.
- `bench_cluster_chaos`: the same, a hundred times, with the sums in `results/distributed.json`.
