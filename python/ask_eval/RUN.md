# Running a model on the 100 questions

No model is called from this repository. This page is for whoever connects one from outside.

## Rules

1. **One question at a time, each in a fresh conversation.** Nothing carries over from question to question.
2. **Tools only.** The model gets the three tools of the MCP server (`list_data`, `run_query`, `refuse`) and nothing else: no files, no web, no code.
3. **No access to this folder.** The model must not see `gold.json`, `gold_a.py`, `gold_b.py`, `questions.py` (it names the kind of each question) or this repository.
4. **One final answer.** It may run as many queries as it likes, but the first final answer counts. No second try, also not after a crash of the client: note it as missing.
5. **No help.** Do not explain the data beyond what the tools say. Do not change the dictionary after seeing mistakes and then run the same questions again and call it a score.
6. Note the exact model, its settings and the date in `--tested`.

## Steps

From the repository root. Once: `cmake --build engine/build --target qb_query qb_make_demo`, then `python -m pip install -r python/requirements-ai.txt`.

```bash
export PYTHONPATH=$PWD/python

# 1. A database with the made-up days
engine/build/apps/qb_make_demo --out /tmp/qb-demo

# 2. The answers match this database (must end with "88 of 88 agree")
python -m ask_eval.build --query engine/build/apps/qb_query --db /tmp/qb-demo

# 3. The server that the MCP client starts (standard input and output)
python -m qb_mcp.server --query engine/build/apps/qb_query --db /tmp/qb-demo --transcript /tmp/ask-calls.jsonl
```

An assistant that can only run commands uses the same server through a small client:

```bash
python -m qb_mcp.call --tool run_query --args '{"plan": {...}}' -- \
  python -m qb_mcp.server --query engine/build/apps/qb_query --db /tmp/qb-demo
```

Give the model this text, with one entry of `questions_public.json` filled in:

> You answer one question about a small tick database. Use only the tools list_data, run_query and refuse. Call list_data first and follow its house rules. If the data cannot answer the question, call refuse and do not guess.
> Question: {question}
> The answer has these fields, in this order: {fields}, written like this: {the matching answer_shapes}.
> End with one line of JSON: {"answer": [...], "plan": {...}} or {"refused": true, "reason": "..."}.

Save one line per question, with its id added:

```json
{"id": "q001", "answer": [123], "plan": {"table": "trades"}}
{"id": "q089", "refused": true, "reason": "There are no company facts in the data."}
```

Then score it:

```bash
python -m ask_eval.score answers.jsonl --tested "model name and version, one question at a time, 26 Dec 2026"
# when all is well, the same with --write, then
python3 scripts/check_results.py
```

The target is 90 of 100, and no guesses among the 12 questions that must be refused.
