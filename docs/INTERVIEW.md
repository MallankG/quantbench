# Interview questions about QuantBench

Thirty questions that an interviewer for quant software may ask, with the answer I would give. Each says what I chose, why, and what it costs. The code behind each answer is linked, so that I can open it and explain it line by line.

**The project in 30 seconds.** "I built a small exchange, and then the research desk that lives on its data. A database stores every market event and answers questions about them. A backtester follows every real order, so mine waits in the queue as it would have. A pricer values options in five ways. Every part is checked against a paper or a known tool, and the misses are published too."

## Numbers to know

The script `scripts/results_table.py` writes this table from `results/`. Read it again before an interview: timings change when they are measured again.

<!-- results: begin (scripts/results_table.py) -->

| Test | Published | Reproduced | Own data | Result |
|---|---|---|---|---|
| VWAP and volume per minute of one stock's day, our engine | - | - | 1.078 ms | measured |
| The same, simple row-by-row version | - | - | 124.1 ms | measured |
| Uneven work, 4 threads, work stealing | - | - | 76.78 ms | measured |
| Uneven work, 4 threads, split evenly | - | - | 105.8 ms | measured |
| Trades joined with their quotes, QuantBench | - | - | 9.998 ms | measured |
| The same, DuckDB | - | - | 1,038 ms | measured |
| The same, Polars | - | - | 247.3 ms | measured |
| Messages by type, QuantBench | - | - | 222.9 ms | measured |
| The same, DuckDB | - | - | 169.6 ms | measured |
| Six columns from disk, our codecs, size of a value | - | - | 9.085 bits | measured |
| The same, FastPFor library | - | - | 15.39 bits | measured |
| Six columns to 64 bits, our codecs, speed | - | - | 0.5210 billion values/s | measured |
| The same, FastPFor library | - | - | 1.011 billion values/s | measured |
| Backtest of the plain maker, time per market event | - | - | 128.7 ± 3.6 nanoseconds | measured |
| 16 backtests on 1 thread | - | - | 7.51 ± 0.27 million events per second | measured |
| 16 backtests on 4 threads | - | - | 24.6 ± 1.9 million events per second | measured |
| American put within 0.01%, Leisen-Reimer tree | - | 685.0 µs | - | measured |
| The same, finite differences | - | 497.5 µs | - | measured |
| Option formula for a list, AVX2, one thread | - | - | 62.02 million a second | measured |
| Small model, C++, median | - | - | 342.2 µs | measured |
| Small model, compiled PyTorch, median | - | - | 734.2 µs | measured |
| Model of the paper's size, C++ with AVX2, median | - | - | 3,508 µs | measured |
| The same, compiled PyTorch | - | - | 3,092 µs | measured |
| Recorder, fastest rate without falling behind | - | - | 4,000,000 messages per second | measured (*) |

(*) Other programs were using the machine during this run, so the time is only a first look.

<!-- results: end -->

## Database

**1. Why columns instead of rows?**
Most questions use two or three of ten fields. With columns I read only those, and similar values next to each other pack well: an event takes 6.451 bytes instead of 80. The cost: to rebuild one complete event I must touch ten places, so looking up single rows is slow. The backtester does need all columns, and pays that price.

**2. How does your compression work?**
A block has 65,536 values, cut into pieces of 256. For each piece I store the lowest value, and how far each value is above it, with as many bits as needed. For times and prices I first take the step from one value to the next. One huge value would make all 256 wide, so I give most values the width they need and put the missing upper bits of the few large ones on a small list. The writer works out six ways to store a block and takes the smallest. The cost: writing is much slower than reading. ([codec.hpp](../engine/include/qb/tickdb/codec.hpp))

**3. Is it better than an existing library?**
On size yes, on speed no. For the same 32-bit numbers it is about 9% smaller than FastPFor's best patched codec and a quarter to 30% slower to unpack. Its loops for each width are better tuned. For the whole job it is 41% smaller, because it knows cents, zeros and order ids, and about half as fast, almost only because of order ids. At work I would use the library, unless size on disk was the problem.

**4. What was the best single idea in the storage?**
Storing order ids by meaning. The order that is deleted now was usually added a few hundred orders ago. So I store "the 12th newest order" and not its number. The two id columns went from 36.8 to 12.3 bits per event. The cost: these columns can't be read without the event type, and they are the slowest to decode.

**5. What happens if the power fails during a write?**
The whole day is built in a hidden folder. I flush each file and each folder, then rename the folder in one step. A reader sees the old day or the new one. I tested it by killing the writer at 56 moments around the system calls. Honest limit: that proves it for a killed program. For a real power cut I rely on the disk telling the truth about its flushes.

**6. Memory-mapped files or io_uring?**
I measured both. From memory, mapped files won, because nothing is copied. From disk there was no clear winner between runs. And unpacking on one core is slower than both, so a faster read would not help a query on one core. So I took the simple one. The cost: little control over when the disk is read, and a read error comes as a signal, not as an error code.

**7. Why does your query engine work on 2,048 rows at a time?**
One row at a time asks "which column, which function?" millions of times. A whole column at a time creates results in between that don't fit into fast memory. A batch of 2,048 asks once per batch and stays in the cache. Compiling each query to machine code could be faster still, but it is much harder to debug.

**8. How do several threads give exactly the same answer?**
Adding fractions in another order changes the last digits. So prices and shares are added as 128-bit whole numbers, where order does not matter. For real fractions, each block is added alone and the blocks are combined in their own order. The thread that did the work no longer shows in the result.

**9. Did work stealing help?**
On work that I made uneven on purpose, yes: 77 instead of 106 milliseconds on four threads. On a busy machine the gain was gone, so I would measure again before I promise it. It costs one compare-and-swap on one 64-bit word.

**10. Is your database faster than DuckDB?**
On eleven of my twelve questions, on one machine, one day and the same thread count, yes. On counting messages by type, DuckDB is faster. Mine wins mostly because the data already lies in the order of the questions, and because it does no planning. DuckDB answers all of SQL, sorts, joins freely and handles data larger than memory. So this shows what a special design is worth, not that my code is better.

**11. How do you make such a race fair?**
Every cell of every answer must agree before a time is written. All tools get the same rows in the same order, their best settings, the same threads, and a warm-up run. I take the median of nine. And I publish the question that I lose.

## Backtester

**12. How do you decide that your order would have been filled?**
Nasdaq's feed shows each visible order, so I give each an arrival number. Mine gets the number of the last message before it landed. If an order behind mine is hit at my price, mine would have been hit first. I also count a trade at a worse price, an order posted through mine, and a hidden trade at my price when nobody visible was ahead. The cost: it needs the full feed and a book per run. ([fills.hpp](../engine/include/qb/backtest/fills.hpp))

**13. Which of these cases would you be tempted to leave out?**
The posted one. The price slips past my quote without any trade, and I would have bought just before it fell. Leaving it out makes the result look better, so I put it in. The result lists the shares by cause, so anybody can check what each case does.

**14. What can your backtester not know?**
How others would have reacted to me, hidden orders that never trade, and orders on other exchanges. That is why I also report a strict rule that only counts trades at worse prices. For one fixed order the truth is likely between the two. For a whole strategy there is no such guarantee, because each fill changes what it does next.

**15. How do you prove that there is no look-ahead?**
By construction and by test. The engine is fed one event at a time and holds nothing later. Then a test replaces everything after a moment with another market and checks that every decision before it is the same. A subtle case: the volatility for the hedge comes from the hour before the option starts, never from its own hour.

**16. How do you model latency?**
One number, from the event to my order's arrival. Splitting it into parts would change nothing, because only the sum decides who is first. During that time the old state counts, so a cancel can lose against a fill. If two things share a nanosecond, the real event goes first. The cost: real delays vary, and mine is constant.

**17. What is a place in the queue worth?**
I dropped pairs of tiny orders at the same moments, one at the front and one at the back, and looked at the price one minute after the fill. On average the front was worth 0.0361 ± 0.0072 ticks more, a tick being one cent. The paper by Moallemi and Yuan found 0.126 in 2013. So the pattern holds and the size does not. One reason is that queues are far shorter now: in BAC, 881 shares stood in front of a new order, against 46,975 in the paper. I never say that I beat or repeat the paper, because the data is another.

**18. How did you get the error bars?**
Orders on one day share that day's moves, so 10,000 orders are not 10,000 independent facts. Each day gets one vote, and the bar comes from how much the eight days differ, with Student's t for so few days. That gives wide bars. Narrow ones would be wrong.

**19. Did your market maker make money?**
No. The plain one lost 259 ± 70 dollars per stock and day after costs. The one by Avellaneda and Stoikov came out at -21 ± 21, which can't be told from zero. In the paper's own simulation I match its tables. The gap is the lesson: the paper assumes random fills and no queue, while real traders hit me mostly just before the price moves against me. With a rebate that only some firms get, a fast maker comes out above zero, but only under the kinder fill rule. I don't count that as evidence.

**20. Order flow explains so much. Why is it not in your strategy?**
It is, and it made things worse: -669 ± 182 dollars per stock and day. Order flow explains the *same* minute, with an R-squared of 61.8 ± 4.1% on unseen half hours. For the next minute the score is below zero, so a plain average does better. A likely second reason, which I did not prove: it moves my quotes more often, and each move gives up the place in the queue.

## Options

**21. Why five methods for one price?**
Each covers a weak spot of another, and they check each other. The formula is exact but only for options used at the end. The tree is quick for American ones. The grid gives many digits for one stock. Simulation is slow but handles payoffs that depend on the path. Longstaff-Schwartz adds early use to it and still works with many stocks, where a grid becomes too big.

**22. How do you know that the prices are right?**
Published values first. The BENCHOP call at 100 agrees to about 14 digits. All 20 American puts of the Longstaff-Schwartz paper agree with its grid within 0.6 cents, and my simulation within 2.2 cents of its simulation. Then rules that need no reference: put-call parity, errors that shrink as fast as theory says, and 200 random options against QuantLib. The random ones matter most. My first grid passed every published case and was wrong by dollars at 200% volatility.

**23. Why does your simulation miss its goal?**
The goal was a relative error of 0.0001 for an American put. The best I got was 0.0056. The random part only halves with four times the paths, the rule for early use is fitted and not perfect, and the option can be used on 50 dates and not at any moment. More paths alone would not fix the last two. For one stock the grid is the right tool.

**24. How do you find implied volatility safely?**
Newton's method follows the slope and is very fast near the answer. When vega (the slope for volatility) is almost zero, the next guess can be wild. So I always keep a range that must hold the answer, and take its middle when Newton leaves it or is too slow. A price that no volatility can give is refused with a reason.

**25. How do you compute the Greeks?**
By automatic differentiation. The code writes each step on a tape and walks back once, which gives the slope for every input. For a simulation with 50 dates that is about five times faster than nudging each input. For one short formula it is no faster, only more exact. It can't give a simulation's gamma, because the payoff's slope jumps at the strike. There I weight the paths instead.

**26. How often should you rebalance a hedge?**
On simulated prices, four times the trades nearly halve the error: 1.948 ± 0.018 times, where the rule says 2. On real prices I got 1.204 times, while costs went up. Almost all of the extra error comes from not knowing the volatility of the next hour. When I cheat and use the volatility that really came, the rule fits again. So on real data the better question is how to forecast volatility, not how often to trade.

## Model, recorder and AI

**27. Your DeepLOB beats the published score. Is it better?**
No. 73.31 against 71.4 as an average of five distances, on the same split, but I trained it another way and with a single seed. My MLPLOB is 0.1 to 1.0 points *below* its paper. The two networks can't be compared with each other either, because MLPLOB sees 144 columns and a longer window, and DeepLOB sees 40. And FI-2010 is from Finland in 2010, so none of this says anything about today's US market.

**28. How do you stop yourself from believing a lucky model?**
Three locks. The days are split: five to train, one to choose, two that nobody opens. The rule that decides was written in code first: on each test day the network must earn more after costs than a straight line, and more than zero over both. And the fingerprints of the frozen models are stored, so nothing can be swapped later. Two test days are still weak evidence, and I say so.

**29. Why write the inference in C++ yourself?**
To get the same bits every time, no memory requests while running, and no large dependency. I fixed the order of the additions, so one window alone and one in a group of 64 agree in every bit. In PyTorch nearly all windows changed in the last digits, though no decision did. C++ and PyTorch made the same decision on 10,000 of 10,000 windows. The cost: only this one network, and only on x86. For the model of the paper's size, my AVX2 version is slower than compiled PyTorch (3.5 against 3.1 milliseconds). Only AVX-512 wins there (2.1). If the network changed every week I would use ONNX Runtime.

**30. Where do you let a language model in, and where not?**
It may turn a question into a query plan, and it may try approved settings in a backtest. It may not write code, open the test days or send an order. These rules sit in the program and not in its instructions, so they hold for any model. For research, every try goes on a log that only grows, and the score gets stricter with each try, because the best of many tries always looks good. I tested that on markets where I had planted the truth: a plain grid search with no AI got 60 of 60 right. A language model got 5 of 6 right. Its one miss: a bad idea that it called "unclear" because one lucky day carried the gain. It told the truth about that day, but it did not say no. So the fixed rule decides, and the model writes the explanation.

## If they ask "What would you do differently?"

- **More days first.** Six days give wide error bars, and most of my results would gain more from data than from code.
- **Real fills.** The only full test of a backtester is to compare it with orders that were really sent.
- **Buy the database.** At a firm I would use an existing one unless there was a measured reason not to. I built mine to learn how it works.
- **A quiet machine from the start.** My first timings ran next to other work, so they could only count as a first look.
