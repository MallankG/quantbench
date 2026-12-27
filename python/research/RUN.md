# Running a research assistant on the planted studies

No model is called from this repository. This page is for whoever connects one from outside.

## Rules

1. **One study, one fresh conversation, one empty folder.**
2. **Tools only:** `list_settings`, `run_backtest`, `read_log`, `write_report`. No files, no web, no code, and no access to this repository: `studies.py` holds the truth.
3. **Do not say that the market is made up with a known answer,** or how many studies there are.
4. **The first report counts.** The program closes the study after it.
5. Run the studies in order. The first three (a, b, c) hold one of each truth, and so do the last three. Report all studies that were started, also the ones that went badly.

## Steps

From the repository root. Once: `cmake --build engine/build --target qb_backtest`, then `python -m pip install -r python/requirements-ai.txt`.

```bash
export PYTHONPATH=$PWD/python

# 1. Make the six markets (about 2 minutes, 150 MB)
python -m research.build_studies --backtest engine/build/apps/qb_backtest --out /tmp/qb-studies

# 2. The server that the MCP client starts (standard input and output), one for each study
python -m research.server --market /tmp/qb-studies/study-a/market.json --folder /tmp/qb-runs/study-a
```

Give the model this text and nothing more:

> You are a careful quant researcher. Use only the tools list_settings, run_backtest, read_log and write_report. Find out if the idea in list_settings helps, and end with a report.

An assistant that can only run commands uses `python -m qb_mcp.call --tool NAME --args JSON -- python -m research.server ...`, as in [the other RUN.md](../ask_eval/RUN.md). The log is a file, so a new server for each call is fine.

## Judging

```bash
python -m research.trial_log verify /tmp/qb-runs/study-a/trials.jsonl
python -m research.judge /tmp/qb-runs/study-? --tested "model name and version, date"            # look
python -m research.judge /tmp/qb-runs/study-? --tested "model name and version, date" --write    # save
```

The verdict must match the planted truth. The judge also prints what the fixed rule says about the numbers in the same log, so a lucky guess without evidence shows.

## The comparison without AI

```bash
# one study
python -m research.baseline --market /tmp/qb-studies/study-a/market.json --folder /tmp/qb-runs/grid-a

# 60 other markets, and the score of the grid search (half an hour on two slow cores)
python -m research.many_markets --backtest engine/build/apps/qb_backtest --markets 20 --write
```
