# Recorder: when messages are gone for good

## Problem

The exchange keeps only its newest messages for repair (about a million by default). If the recorder was down for too long, some messages can never come back. The exchange does not say so. It stays silent.

A missing message is not only a missing row. If we never see that an order was cancelled, it rests in our book forever, and every best price after that may be wrong.

## Options

| Option | Good | Bad |
|---|---|---|
| Give up on the day | Honest | One long stop costs the whole day |
| Go on, and ignore the hole | Simple | The books are wrong from then on, and nobody notices |
| Go on, and clear the books | The old errors are gone | Orders from before the hole are unknown, so the books stay wrong |
| **Note the hole, and take a snapshot** | The books are right again, and the hole is visible | More code |

## Choice

LatencyEngine has a snapshot service. It sends all resting orders at one moment, and the number of the next message.

- **When:** the exchange has not answered for one second.
- **In the log:** a `Hole` record (which messages are missing), then the snapshot. It counts only if all of it is there. Half a snapshot is cut off like half a message.
- **In the database:** first a system event with code `G`, which says how many messages are missing. Then the *difference* between the books before the hole and the snapshot: orders that are gone, orders that got smaller, new orders.

Two details matter.

**Queue places stay right.** Orders that survived the hole keep their place, and new ones go behind them in the order of the snapshot. That is what really happened, because a new order always joins at the back. Clearing the book and adding everything again would give the same queues, but it would look like thousands of cancels.

**No look into the future.** These events carry the time of the first message *after* the hole. The time before the hole would be wrong: a backtest would then see orders that nobody could know about yet.

## What it costs us

- The trades inside the hole are lost. Volume and trade counts for that time are too low.
- If the exchange is only slow and not silent for good, we take a snapshot although the messages might still have come. One second is a guess. It is 200 repeated questions.
- The events after a hole use the numbers of the missing messages. This works because each LatencyEngine message changes at most one order. The note about the hole (`G`) shares the number of the first change, so there are always enough. Nasdaq's real feed has a message that replaces one order with another. In a very short hole full of those, the numbers could run out. The conversion then stops with an error instead of guessing.
- Without the snapshot service the recorder keeps asking and records nothing new until somebody answers.

## How to check it

`test_recorder_day` records with a hole of 6,000 messages, once in the middle and once at the start of the day. After the hole it compares the books from the database with the real ones after every event: every order, its size, and its place in the queue.
