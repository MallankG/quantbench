# 100 questions for "Ask the tape"

**These questions were written for this project, by the people who built it. They are not a public test, and the owner should read and correct them before the score is quoted.** Do not compare the score with scores on other tests.

They run on made-up days, so everything here can be published.

| File | What it is |
|---|---|
| `questions.py` | The questions, their kind, and the shape of each answer |
| `gold_a.py` | Answers, first way: query plans for the C++ engine |
| `gold_b.py`, `tape.py` | Answers, second way: plain Python over the raw events |
| `build.py` | Runs both ways, compares, writes the two files below |
| `questions_public.json` | What a model may see: questions without answers or kinds |
| `gold.json` | The answers. **Keep it away from the model** |
| `score.py` | Compares answers with the gold and writes the result |
| `RUN.md` | How to run a model on it |
| `DISAGREEMENTS.md` | Where the two ways differed, and why |

## What is in it

88 questions with an answer and 12 that must be refused, because the data does not hold it: earnings, client names, option prices, a missing day, and so on.

| Kind | Count | Example |
|---|---|---|
| Single number | 14 | How many shares of ACME traded? |
| Ranking | 11 | Which minute had the most volume? |
| Time bucket | 12 | VWAP for each ten minutes |
| Comparison | 12 | Was the spread wider on one day or the other? |
| As-of join | 8 | The mid just before the biggest trade |
| Time-weighted | 7 | Average spread, weighted by how long each lasted |
| Auction | 8 | Volume with and without the opening auction |
| Hidden trades | 2 | How many trades hit a hidden order? |
| Loose wording | 9 | "How wide was CRUX?" The house rules in the dictionary decide |
| Trick | 5 | The spread before the open, which is negative |
| Must refuse | 12 | When does ACME report earnings? |

## How an answer is judged

Values are compared, not plans. Counts and shares must be exact, prices within half a cent, spreads and other small averages within 1%, money within 0.1%, percentages within 0.1 of a point. A right refusal counts as a right answer. Guesses and needless refusals are also counted on their own.

**Known weak points:** the made-up market is simple and calm, so some answers are unsurprising (the first minute is often the busiest). There are no hidden trades in it, so those two answers are zero. All questions are in English.
