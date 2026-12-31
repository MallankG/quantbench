# Security, on one page

The public server is open to everybody and trusts nothing it receives. It can only read, it holds no secrets, and its data is made up. So the worst that a visitor should be able to do is to keep it busy for a while.

## What the public server accepts

Only `GET`, `HEAD` and `POST`, on the addresses in [CONTRACTS.md](CONTRACTS.md#4-http-appsqb_servercpp-all-under-api). Every `POST` body is JSON.

| Threat | Protection |
|---|---|
| A huge body | At most 64 KB, also when it comes in pieces and does not say how long it is |
| Strange names | Days and stocks are looked up in the list of what exists. Text from outside never becomes a path. Unknown columns, settings and fields are refused |
| Strange numbers | Each has a range. "Not a number" and infinity are refused |
| A question that reads everything | 50 million rows, 100,000 cells, 2 seconds and 1,000 rows of answer. The rows are counted before anything is read |
| An expensive price, backtest or hedge | Limits on steps, paths and dates, and only two such jobs at a time. Others wait up to 8 seconds and then get "busy" |
| Many visitors | 8 are served at once and 64 may wait. One query at a time gets extra threads, so load does not multiply |
| Slow or idle visitors | 5 seconds to send or to read. One request per connection |
| Text that a browser could run | Answers are JSON, with headers that forbid guessing the type and loading anything |
| Learning about our insides | A mistake of ours gives "Something went wrong". Details go to the log only |
| A damaged database or model file | A checksum for each block. Model files are checked before use. Fuzzers feed both with random bytes |

The container runs the server as an ordinary user and holds only the program, the made-up days, the prepared questions and a model trained on made-up days. Encryption is the job of the web host in front of it.

## What is not protected

- **There is no limit per visitor.** Somebody who sends many expensive requests can keep both places for prices and backtests busy, and others get "busy".
- **There is no login.** Everything on the server is meant to be public.
- **Outside the public server, the tools trust their user.** `qb_query`, `qb_ingest` and the recorder read and write the folders you name.
- **The coordinator and its workers trust each other.** There is no password and no encryption between them. Whoever reaches the port can fetch the days in the plan and send wrong answers. It listens on this machine only, unless you say otherwise. Use a private network, and never give it Nasdaq days on a public one. What a worker sends never becomes a path or a command, and a worker checks each day it fetched by its fingerprint. That finds damage, not an attacker.
- **The recorder has no encryption and no signatures,** like the feed of LatencyEngine that it listens to. A forged packet on the same network would be believed. Use it on one machine or on a trusted network.

## The website

It is only files. It has no login, no cookies and no tracking. The browser keeps the colour theme and whether the guide was shown. The host's headers allow scripts, styles, pictures and connections only from the site's own address, and no other site may show it in a frame. No language model runs behind it: the prepared questions are fixed plans.

## What the AI may never do

| Rule | Where it is enforced |
|---|---|
| Never send an order | There is no order tool, and no exchange to send one to |
| Never write or run code | [Ask the tape](decisions/ask-the-tape.md) has three tools and the [research assistant](decisions/research-assistant-fences.md) has four. None takes code or a file name |
| Never use a column that does not exist | The C++ engine checks each plan and refuses |
| Never see the final test days | `research/days.py` refuses 17 and 18 December 2025 before any file is opened, whatever a settings file says |
| Never change more than the approved settings | Each has a range in `research/lab.py` |
| Never hide a try | Every try is added to a log in which each line holds the fingerprint of the line before. The report gets its counts from the program |
| Never pass the risk limits | `RiskGate` checks each simulated order after the strategy, with plain numbers |

These rules do not depend on how the model was asked, because they are not in its instructions. Two limits are worth knowing. The log shows edits, but somebody who can rewrite both the log and the report can still cheat. And a person at the keyboard can open the final days with one word, `--final`. That word stops accidents, not intent.

## Market data

**Nasdaq's files are never published again.** They are free to download, but we found no terms that allow passing them on. So:

- No day file, no database made from one and no row from either is in this repository, in the tests, on the site or in an error message. `.gitignore` blocks the usual file types, and `scripts/fetch_nasdaq.sh` writes to a folder that you name outside.
- Only summary numbers, such as averages and scores, are published.
- Tests and the public demo use days that LatencyEngine's own matching engine makes up, with invented companies.
- FI-2010 (CC BY 4.0) may be shared with credit. The repository holds a model trained on it and a small file of windows to compare with PyTorch, not the dataset.

## Secrets

There are none. No program here needs a key or a password. `.env` files are ignored by git, and the CI has read-only rights and no secrets.

## If you find a problem

Open an issue with the input that triggers it. For a crash in a reader, please attach the exact bytes, but never bytes from a Nasdaq file.
