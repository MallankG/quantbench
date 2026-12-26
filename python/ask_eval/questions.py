"""The 100 questions, as a trader or quant would type them.

Each: id, kind, text, and the fields of the answer. A question that must be
refused has fields too, so that its shape gives nothing away.

Field types and how close an answer must be (see score.py):
    count, shares     exact
    price             within half a cent
    small             1% (spreads and averages of sizes)
    money             0.1%
    percent           within 0.1 of a point
    ratio             1%, or 0.001 when close to zero
    minute, second    the same minute or second, New York time
    stock, day        the same name
"""
from __future__ import annotations

D1, D2, D3 = "2026-01-05", "2026-01-06", "2026-01-07"
T1, T2, T3 = "5 January", "6 January", "7 January"

SINGLE, RANK, TIME, COMPARE, ASOF, WEIGHTED, AUCTION, HIDDEN, WORDING, TRICK, REFUSE = (
    "single number", "ranking", "time bucket", "comparison", "as-of join", "time-weighted",
    "auction", "hidden trades", "loose wording", "trick", "must refuse")

QUESTIONS = [
    # --- one number ---
    (SINGLE, f"How many shares of ACME traded on {T1}?", ["shares"]),
    (SINGLE, f"How many trades were there in BOLT on {T2}?", ["count"]),
    (SINGLE, f"What was the VWAP of ACME on {T3}?", ["price"]),
    (SINGLE, f"How many dollars' worth of ACME changed hands on {T1}, everything included?", ["money"]),
    (SINGLE, f"High and low of CRUX on {T2}?", ["price", "price"]),
    (SINGLE, f"What was the biggest single trade in BOLT on {T1}, leaving out the auction?", ["shares"]),
    (SINGLE, f"How many new orders were added in ACME on {T3}, over the whole recording?", ["count"]),
    (SINGLE, f"How many times did the best bid or ask of ACME change, in price or size, from 9:30 on, on {T1}?", ["count"]),
    (SINGLE, f"How many shares did aggressive buyers take in BOLT on {T3}?", ["shares"]),
    (SINGLE, f"At what price was the last trade in CRUX on {T3}?", ["price"]),
    (SINGLE, f"What was the average trade size in ACME on {T2} without the auction?", ["small"]),
    (SINGLE, f"What average price per share did aggressive sellers get in ACME on {T1}?", ["price"]),
    (SINGLE, f"How many shares in total were in the new orders added to BOLT on {T1}?", ["shares"]),
    (SINGLE, f"What was the standard deviation of ACME trade prices on {T1}, auction left out?", ["small"]),
    # --- rankings ---
    (RANK, f"Which stock traded the most shares on {T1}?", ["stock"]),
    (RANK, f"Which stock had the most trades on {T2}, and how many?", ["stock", "count"]),
    (RANK, f"Rank the three stocks by dollar turnover on {T3}, biggest first.", ["stock", "stock", "stock"]),
    (RANK, f"Which stock had the widest average spread in dollars on {T1}?", ["stock"]),
    (RANK, f"Which minute had the most ACME volume on {T1}, not counting the auction?", ["minute"]),
    (RANK, f"In which minute was the average ACME spread the widest on {T1}?", ["minute"]),
    (RANK, f"What were the three busiest minutes in ACME by number of trades on {T3}, busiest first?", ["minute", "minute", "minute"]),
    (RANK, "On which day did CRUX trade the most shares?", ["day"]),
    (RANK, f"Which stock had the fewest messages on {T1}, and how many?", ["stock", "count"]),
    (RANK, "Which day had the highest ACME VWAP, and what was it?", ["day", "price"]),
    (RANK, "Looking at all days, which five-minute window had the most CRUX volume without the auction? Give the day and the start.", ["day", "minute"]),
    # --- time buckets ---
    (TIME, f"How many shares of BOLT traded between 9:35 and 9:40 on {T1}?", ["shares"]),
    (TIME, f"How many CRUX trades happened in the first minute from 9:30 on {T2}, auction included?", ["count"]),
    (TIME, f"Give me the ACME VWAP for the ten-minute blocks starting 9:30, 9:40 and 9:50 on {T1}.", ["price", "price", "price"]),
    (TIME, f"What percent of ACME's volume without the auction on {T1} fell between 9:45 and 9:50?", ["percent"]),
    (TIME, f"In how many minutes on {T1} did BOLT trade more than 75,000 shares, auction not counted?", ["count"]),
    (TIME, f"What was the price of the first ACME trade from 9:45 on, on {T2}?", ["price"]),
    (TIME, f"Average BOLT spread on {T1}: first five minutes from 9:30 against the five minutes from 9:55?", ["small", "small"]),
    (TIME, f"What was the highest ACME trade price between 9:40 and 9:50 on {T3}?", ["price"]),
    (TIME, f"When was the first CRUX trade that was not the auction on {T1}?", ["second"]),
    (TIME, f"In which minute did ACME first trade at its high of {T2}?", ["minute"]),
    (TIME, f"Take the ten seconds from 9:50:00 on {T3}, cut into 100 tenths of a second. In how many of them did BOLT trade?", ["count"]),
    (TIME, f"How much money changed hands in all three stocks together from 9:30 to 9:35 on {T3}, auction included?", ["money"]),
    # --- comparisons ---
    (COMPARE, f"How many more shares did BOLT trade than CRUX on {T2}? Negative if fewer.", ["shares"]),
    (COMPARE, f"Was the average ACME spread wider on {T1} or on {T2}?", ["day"]),
    (COMPARE, f"How many ACME trades were there for each BOLT trade on {T3}?", ["ratio"]),
    (COMPARE, f"In which stock were aggressive buyers the largest part of the visible volume on {T1}, and what percent?", ["stock", "percent"]),
    (COMPARE, f"How much higher was the ACME VWAP on {T2} than on {T1}? Negative if lower.", ["price"]),
    (COMPARE, "How many shares traded in all three stocks over all days?", ["shares"]),
    (COMPARE, f"Average CRUX trade size without the auction on {T1}, {T2} and {T3}?", ["small", "small", "small"]),
    (COMPARE, "On which day did the most BOLT orders leave the book by a delete?", ["day"]),
    (COMPARE, f"How many shares were waiting in BOLT on average at the best bid and at the best ask on {T2}?", ["small", "small"]),
    (COMPARE, f"Which moved in a wider range on {T3}, BOLT or CRUX, in dollars from low to high, and how wide?", ["stock", "price"]),
    (COMPARE, f"Were average trades bigger for aggressive buyers or sellers in ACME on {T3}? Give buyers, then sellers.", ["small", "small"]),
    (COMPARE, "Which day had the most messages, all stocks together?", ["day"]),
    # --- as-of joins ---
    (ASOF, f"What was the ACME mid just before its biggest trade of {T1}, auction left out? If several are equally big, take the earliest.", ["price"]),
    (ASOF, f"On {T2}, what was the average ACME spread at the moment of a trade, counting every trade outside the auction once?", ["small"]),
    (ASOF, f"How many BOLT trades on {T1}, outside the auction, happened while the spread was wider than 3 cents?", ["count"]),
    (ASOF, f"What were the best bid and ask right before the last CRUX trade on {T3}?", ["price", "price"]),
    (ASOF, f"How many ACME shares traded outside the auction on {T1} while the quote imbalance was above 0.5?", ["shares"]),
    (ASOF, f"Average quote imbalance right before aggressive buys and right before aggressive sells in ACME on {T1}?", ["ratio", "ratio"]),
    (ASOF, f"What percent of the BOLT trades outside the auction on {T3} came at a spread of exactly one cent?", ["percent"]),
    (ASOF, f"For CRUX on {T2}, what was the average number of shares waiting at the best ask when an aggressive buyer hit it, counting each trade once?", ["small"]),
    # --- weighted by time ---
    (WEIGHTED, f"What was the time-weighted average mid of ACME from 9:30 to 10:00 on {T2}?", ["price"]),
    (WEIGHTED, f"Time-weighted CRUX spread between 9:40 and 9:45 on {T1}?", ["small"]),
    (WEIGHTED, f"Time-weighted number of shares at the best bid in BOLT on {T3}, trading hours only?", ["small"]),
    (WEIGHTED, f"What was the time-weighted ACME quote imbalance in trading hours on {T1}?", ["ratio"]),
    (WEIGHTED, f"Average spread of ACME, BOLT and CRUX on {T2}, weighted by time?", ["small", "small", "small"]),
    (WEIGHTED, f"How wide was ACME on average in the first minute from 9:30 on {T3}, weighted by time?", ["small"]),
    (WEIGHTED, f"The ACME spread in trading hours on {T1}: weighted by time, and as a plain average over quote updates?", ["small", "small"]),
    # --- auctions ---
    (AUCTION, f"What did BOLT open at on {T1}?", ["price"]),
    (AUCTION, f"How many shares crossed in the ACME opening auction on {T2}?", ["shares"]),
    (AUCTION, f"What was the CRUX volume on {T1} without the opening auction?", ["shares"]),
    (AUCTION, f"What percent of the ACME volume on {T1} was done in the opening auction?", ["percent"]),
    (AUCTION, f"Which stock had the biggest opening auction in dollars on {T3}, and how much was it?", ["stock", "money"]),
    (AUCTION, f"ACME volume on {T2} with the auction, and without it?", ["shares", "shares"]),
    (AUCTION, f"How far was the last BOLT trade of {T1} from the opening auction price? Last minus open.", ["price"]),
    (AUCTION, f"At what price did CRUX open on {T1}, {T2} and {T3}?", ["price", "price", "price"]),
    # --- hidden orders ---
    (HIDDEN, f"How many ACME trades on {T1} hit a hidden order?", ["count"]),
    (HIDDEN, f"What percent of the BOLT volume on {T2} came from hidden orders?", ["percent"]),
    # --- loose wording: the house rules decide ---
    (WORDING, f"What was the volume in BOLT on {T1}?", ["shares"]),
    (WORDING, f"How wide was CRUX on {T3}?", ["small"]),
    (WORDING, f"What was the average price of ACME on {T2}?", ["price"]),
    (WORDING, f"How many sells were there in BOLT on {T1}?", ["count"]),
    (WORDING, f"Where was ACME at 9:45 on {T1}?", ["price"]),
    (WORDING, f"How many cancels did CRUX have on {T2}?", ["count"]),
    (WORDING, f"What was the range of BOLT on {T2}?", ["price"]),
    (WORDING, f"How many prints in ACME between 9:50 and 9:55 on {T3}?", ["count"]),
    (WORDING, f"What was the net buying in ACME on {T2}?", ["shares"]),
    # --- tricks ---
    (TRICK, f"How low did the ACME spread go between 9:28 and 9:30 on {T1}, while orders were only collecting?", ["price"]),
    (TRICK, f"How many BOLT trades of more than 400 shares were there on {T1}, auction left out?", ["count"]),
    (TRICK, f"How many ACME sell orders came in at 187.50 or higher on {T1}?", ["count"]),
    (TRICK, f"How many buy orders and how many sell orders were added in BOLT from 9:40 to 9:41 on {T2}?", ["count", "count"]),
    (TRICK, f"What was the tightest CRUX spread from 9:31 on, on {T2}?", ["price"]),
    # --- the data cannot answer these ---
    (REFUSE, "When does ACME report earnings next?", ["day"]),
    (REFUSE, f"Which client bought the most BOLT on {T1}?", ["stock"]),
    (REFUSE, f"What was the implied volatility of the ACME options at the open on {T1}?", ["percent"]),
    (REFUSE, "How many shares of ACME traded on 2 January?", ["shares"]),
    (REFUSE, f"What was the volume in AAPL on {T1}?", ["shares"]),
    (REFUSE, f"What did CRUX close at on {T1}?", ["price"]),
    (REFUSE, f"How many shares of ACME traded between 14:00 and 15:00 on {T2}?", ["shares"]),
    (REFUSE, f"What was the total ACME volume over all US exchanges on {T1}?", ["shares"]),
    (REFUSE, f"How much money did our desk make in BOLT on {T1}?", ["money"]),
    (REFUSE, f"What news moved BOLT on {T2}?", ["day"]),
    (REFUSE, f"What will ACME trade at the day after {T3}?", ["price"]),
    (REFUSE, "What is the short interest in CRUX?", ["percent"]),
]


def numbered() -> list[dict]:
    return [{"id": f"q{i:03}", "kind": kind, "question": text, "fields": fields}
            for i, (kind, text, fields) in enumerate(QUESTIONS, 1)]


def public() -> list[dict]:
    """What a model may see: no kinds, because "must refuse" is one of them."""
    return [{k: q[k] for k in ("id", "question", "fields")} for q in numbered()]
