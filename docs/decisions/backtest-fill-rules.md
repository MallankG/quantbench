# When would our order have traded?

Code: [fills.hpp](../../engine/include/qb/backtest/fills.hpp). Tests: [test_backtest_fills.cpp](../../engine/tests/test_backtest_fills.cpp).

## Problem

A backtest puts an order into a past day. That order is not in the data, so the program must decide if it would have traded. A kind answer here makes every strategy look good.

Orders at one price trade oldest first. Nasdaq's feed shows each visible order, so we can know who was ahead of us.

## Options

| Option | Good | Bad |
|---|---|---|
| Fill when the price touches ours | Simple | Far too kind: ignores the queue |
| Guess our place from total shares per price | Works without single orders | A cancel may have been ahead of us or behind us. You must guess |
| **Follow every real order** | No guess for visible orders | Needs the full order feed |

## Choice

Every real order gets an **arrival number**: the place in the file of the message that added it. A replaced order gets a new number, because it goes to the back. Ours gets the number of the last message before it landed.

The `queue` rule counts a fill in four cases. The `strict` rule counts only the second.

| Name | What happened | Why we would have traded |
|---|---|---|
| Behind | A real order that should trade after ours was hit | Ours would have been hit first |
| Through | The market traded at a worse price than ours | Our better price would have been found first |
| Posted | Somebody posted an order on the other side, at our price or through it | With ours in the book it would have traded and not rested |
| Hidden | A hidden order traded at our price, and no visible order was ahead of us | Visible orders go before hidden ones at the same price |

The design listed only Behind and Through. We added the other two for these reasons.

- **Posted** is mostly bad news for us. The price slips past our quote without a single trade, and we would have bought just before it fell. Leaving these fills out makes a market maker look better than it is.
- **Hidden** trades have a side field, but Nasdaq fills in "buy" every time. We checked one real day: 392,022 out of 392,022. So the rule uses only the price.

The result lists how many shares came from each case (`shares_by_cause`), so anybody can take one out again.

## Details that matter

- **Cancels ahead of us** need no code. The order is gone, so it can no longer trade before us.
- **Shares.** One event of 50 shares gives us at most 50. A big seller shows up as several events, so the parts add up.
- **Another price.** Some executions happen at a different price than the order showed. The queue uses the order's own price. "Through" uses the trade price.
- **Auctions and halts.** They never fill us. Our orders are pulled as soon as the stock leaves normal trading, because our size could have changed the auction price.
- **Post-only.** If our order would trade at once when it lands, the exchange refuses it. We do not move the price by ourselves; the strategy decides again.
- **The same nanosecond.** The real event goes first. We never win a tie.

## Why two rules

`strict` can never fill more shares than `queue` for the same single order. A test checks this on random days, and checks both against a slow version in which our order really stands in a list. So the two give a range.

This holds for one fixed order. A whole strategy can end up anywhere, because each fill changes what it does next.

## What it costs us

- Our orders do not change history. Nobody reacts to them. Keep them small.
- After a Posted fill the real order is still in the book, although in our story it is partly gone.
- One extra number per order (4 MB per run) and one extra lookup per new order.
