# The website plays a recording

## Problem

A page should show what happens when a worker dies. It must be honest, and it must not give visitors something that they can break or that costs money.

## Options

| Option | For | Against |
|---|---|---|
| Let visitors start workers and kill them | Real and live | Several programs for each visitor, on a server that is small and only reads |
| An animation drawn by hand | Easy to make clear | It would show what we hope happens |
| **A real run, recorded once** | It happened, and it costs nothing to show | Everybody sees the same run |

## Choice

`scripts/record_cluster.py` starts the real coordinator and four real workers on a made-up day, and kills one with `kill -9` after a third of the jobs. The coordinator writes down each step (`--story`), and the page plays that file. The script refuses to write it if the result differs from that of one machine, or if no worker was lost.

- **The page works everything out from the steps.** The squares, the counts and the sentences follow the recording, so a new recording cannot leave an old claim behind.
- **Slower than real.** The run takes some seconds and is played five times slower. The page says so.
- **A shorter limit.** A worker normally counts as dead after five seconds of silence. In the recording it is two, because otherwise the copies at the end rescue all jobs before that. The page shows the number.
- **Not only colour.** Each square carries the letter of its worker while the job is out, each state has a word and an icon, and the counts are also there for a screen reader.

## What it costs us

The recording has to be made again when the format changes. It shows one lucky or unlucky order of things. How often it goes right is in [distributed-runs](distributed-runs.md), not here.

## How to check it

`cluster.test.ts` plays a small run written by hand, and checks that in the recording every job is finished once although a worker died. A browser test clicks through it on three screen sizes.
