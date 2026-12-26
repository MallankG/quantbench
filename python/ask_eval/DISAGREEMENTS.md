# Where the two ways of answering disagreed

Each of the 88 answerable questions has two answers: a query plan (`gold_a.py`) and plain Python over the raw events (`gold_b.py`). This page lists every difference that was found, and what was done.

**First full comparison: 86 of 88 agreed.** After the fixes: 88 of 88. The numbers in the table are from the first version of the made-up days, which changed later. On the final days all 88 agreed at once.

| Question | Plan said | Python said | Who was wrong | What was done |
|---|---|---|---|---|
| q020 In which minute was the average ACME spread the widest? | 10:00 | 09:58 | The plan | It had no end time. The last quote of the day then counts until midnight, so there was a "minute" at 10:00 that lasts for hours. The plan now ends at 10:00 |
| q046 Shares waiting in BOLT at the best bid and ask, on average | 214 and 556 | 3,414 and 2,132 | The plan | The same mistake: 14 hours of silence after the recording outweighed 30 minutes of trading |

**The same mistake sat in two more plans, where the answers agreed by luck:** q018 (which stock had the widest spread) and q039 (which day had the wider spread). Comparing answers alone would not have found them. They were fixed too.

This is an easy trap for anybody who asks the engine, so the dictionary now has a house rule about it. The rule was added before any model saw the questions.

## Found while preparing, before the first comparison

| What | How it showed | What was done |
|---|---|---|
| Both ways looked for the opening auction by its letter, O | In LatencyEngine's made-up day every auction has the letter H (reopening). The Python program stopped with an error, and the plans would have returned nothing | The program that makes the public days now writes O, as Nasdaq does. The Python way finds the auction by its kind, not its letter |
| "Tightest CRUX spread in trading hours" gave -0.14 | At 09:30:00 exactly, the auction is taken off the book order by order. In between, the best prices cross, all in one nanosecond | The question now starts at 9:31. Its old answer was right by the letter and useless |
| "In how many minutes did BOLT trade more than 10,000 shares?" gave all 30 | The limit was a guess made before seeing the data | The limit is now 75,000 |
| "In how many seconds of the first minute did BOLT trade?" gave all 60 | The same | It now counts tenths of a second at 9:50 |

## What this tells

Two of 88 is a low rate, and it flatters: the same project wrote both answers, on the same day, with the same house rules in mind. The mistakes that were left are the ones where a query runs fine and answers something else. That is exactly what the 100 questions are there to catch.
