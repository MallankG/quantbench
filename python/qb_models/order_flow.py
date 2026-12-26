"""How much of a price move does order flow explain? Two published designs on our own days.

Input: the tables that qb_flow prints, bars of ten seconds. Bars add up, so minutes
are sums of six bars and nothing has to be read twice.

Design 1 (Cont, Kukanov and Stoikov): ten-second price changes in cents against the
order flow at the best price. One straight line for each stock and half hour.
Design 2 (Cont, Cucuringu and Zhang): one-minute log returns against order flow divided
by the average depth. One line for each stock and half hour, scored on the same half hour
and on the next one. "Integrated" flow squeezes ten levels into one number with the first
principal component. A last test asks for the NEXT minute instead of the same one.
"""
import argparse
import pathlib

import numpy as np
import pandas as pd
from scipy import stats

from . import results

LEVELS = 10
FLOW = [f"flow{m}" for m in range(1, LEVELS + 1)]
OPEN, FIRST, LAST = 9.5 * 3600, 10 * 3600, 15.5 * 3600  # seconds; the studies use 10:00 to 15:30
HALF_HOUR = 1800
LAGS = (1, 2, 3, 5, 10, 20, 30)  # minutes, as in the paper's prediction test


# --- Straight lines -------------------------------------------------------

def fit_line(x: np.ndarray, y: np.ndarray) -> np.ndarray:
    """Least squares with a constant. `x` is one column or many. The constant comes first."""
    return np.linalg.lstsq(np.column_stack([np.ones(len(x)), x]), y, rcond=None)[0]


def line_at(line: np.ndarray, x: np.ndarray) -> np.ndarray:
    return np.column_stack([np.ones(len(x)), x]) @ line


def r_squared(y: np.ndarray, guess: np.ndarray, plain: np.ndarray | float | None = None) -> float:
    """1 - squared errors / squared errors of the plain guess (the average, unless given).

    Not a number when the price never moved: then there is nothing to explain.
    """
    base = np.sum((y - (y.mean() if plain is None else plain)) ** 2)
    return float(1 - np.sum((y - guess) ** 2) / base) if base > 0 else float("nan")


def adjusted(r2: float, rows: int, inputs: int) -> float:
    """Takes back what R-squared gains by chance from each extra input."""
    return 1 - (1 - r2) * (rows - 1) / (rows - inputs - 1)


def first_component(x: np.ndarray) -> np.ndarray:
    """Weights of the first principal component, scaled so that their sizes add up to 1."""
    _, _, v = np.linalg.svd(x - x.mean(axis=0), full_matrices=False)
    w = v[0] * (1 if v[0].sum() >= 0 else -1)  # its sign is arbitrary; more buying must count as plus
    return w / np.abs(w).sum()


# --- From bars to minutes -------------------------------------------------

def minutes(bars: pd.DataFrame) -> pd.DataFrame:
    """Sums ten-second bars into minutes and divides the flow by the average depth of one level side."""
    g = bars.assign(minute=bars.start // 60 * 60).groupby(["day", "symbol", "minute"], sort=True)
    out = g[FLOW + ["updates", "depth_sum"]].sum()
    out["mid_open"], out["mid_close"] = g.mid2_open.first() / 2, g.mid2_close.last() / 2
    return out.reset_index().rename(columns={"minute": "start"})


def scaled_flow(m: pd.DataFrame) -> np.ndarray:
    depth = m.depth_sum.to_numpy() / np.maximum(m.updates.to_numpy(), 1) / (2 * LEVELS)
    return m[FLOW].to_numpy() / np.maximum(depth, 1)[:, None]


def usable(open_: np.ndarray, close: np.ndarray) -> bool:
    return bool((open_ > 0).all() and (close > 0).all())


# --- The two designs ------------------------------------------------------

def ten_second_scores(bars: pd.DataFrame) -> pd.DataFrame:
    rows = []
    inside = bars[(bars.start >= FIRST) & (bars.start < LAST)]
    for (day, symbol, window), b in inside.groupby(["day", "symbol", (inside.start - FIRST) // HALF_HOUR]):
        if not usable(b.mid2_open.to_numpy(), b.mid2_close.to_numpy()):
            continue
        y = (b.mid2_close - b.mid2_open).to_numpy() / 200  # twice the price in 1/10000 dollar, to cents
        row = {"day": day, "symbol": symbol, "window": window, "bars": len(b)}
        for name, column in (("all", "flow1"), ("still", "still")):
            x = b[column].to_numpy(dtype=float)
            line = fit_line(x, y)
            row[name] = r_squared(y, line_at(line, x))
            row[name + "_slope"] = line[1]
        row["depth"] = b.depth_sum.sum() / max(b.updates.sum(), 1) / (2 * LEVELS)
        rows.append(row)
    return pd.DataFrame(rows)


def minute_scores(m: pd.DataFrame) -> pd.DataFrame:
    rows = []
    for (day, symbol), d in m[(m.start >= FIRST) & (m.start < LAST)].groupby(["day", "symbol"]):
        flow, window = scaled_flow(d), ((d.start - FIRST) // HALF_HOUR).to_numpy()
        opened, closed = d.mid_open.to_numpy(), d.mid_close.to_numpy()
        parts = {w: window == w for w in np.unique(window)}
        for w, now in parts.items():
            if not usable(opened[now], closed[now]):
                continue
            y = np.log(closed[now] / opened[now])
            nxt = parts.get(w + 1)
            has_next = nxt is not None and usable(opened[nxt], closed[nxt])
            row = {"day": day, "symbol": symbol, "window": w}
            # The weights come from the window that fits the line, so the next one is truly unseen.
            weights = first_component(flow[now])
            for name, x in (("best", flow[:, 0]), ("ten", flow @ weights)):
                line = fit_line(x[now], y)
                row[name + "_in"] = adjusted(r_squared(y, line_at(line, x[now])), int(now.sum()), 1)
                row[name + "_out"] = float("nan")
                if has_next:
                    y_next = np.log(closed[nxt] / opened[nxt])
                    row[name + "_out"] = r_squared(y_next, line_at(line, x[nxt]))
            rows.append(row)
    return pd.DataFrame(rows)


def rolling_forecast(x: np.ndarray, y: np.ndarray, fit: int = 30) -> tuple[float, int]:
    """Forecasts y[t] from x[t], with a line fitted on the `fit` rows before it. Returns R-squared and count.

    The plain guess is the average of the same `fit` rows, so 0 means "no better than that".
    """
    guess, plain = np.empty(len(y) - fit), np.empty(len(y) - fit)
    for t in range(fit, len(y)):
        past = slice(t - fit, t)
        guess[t - fit] = line_at(fit_line(x[past], y[past]), x[t:t + 1])[0]
        plain[t - fit] = y[past].mean()
    return r_squared(y[fit:], guess, plain), len(guess)


def next_minute_scores(m: pd.DataFrame) -> pd.DataFrame:
    """Order flow of the last 1, 2, 3, 5, 10, 20 and 30 minutes against the return of the next one."""
    rows = []
    for (day, symbol), d in m[(m.start >= OPEN) & (m.start < LAST)].groupby(["day", "symbol"]):
        opened, closed = d.mid_open.to_numpy(), d.mid_close.to_numpy()
        flow = np.cumsum(np.concatenate([[0], d.flow1.to_numpy()]))
        depth = np.cumsum(np.concatenate([[0], d.depth_sum.to_numpy()]))
        updates = np.cumsum(np.concatenate([[0], d.updates.to_numpy()]))
        end = np.arange(max(LAGS), len(d))  # minutes [0, end) are over; the target is minute `end`
        if len(d) != (LAST - OPEN) // 60 or not usable(opened[end], closed[end]):
            continue
        x = np.column_stack([(flow[end] - flow[end - k]) * 2 * LEVELS *
                             (updates[end] - updates[end - k]) / np.maximum(depth[end] - depth[end - k], 1)
                             for k in LAGS])
        y = np.log(closed[end] / opened[end])
        rows.append({"day": day, "symbol": symbol, "seven_lags": rolling_forecast(x, y)[0],
                     "one_lag": rolling_forecast(x[:, :1], y)[0]})
    return pd.DataFrame(rows)


def noise_score(days: int = 200, seed: int = 1) -> float:
    """What the seven-lag test gives on pure noise: the price of fitting 8 numbers to 30 rows."""
    rng = np.random.default_rng(seed)
    scores = []
    for _ in range(days):
        flow = np.cumsum(rng.normal(size=361))
        end = np.arange(30, 360)
        x = np.column_stack([flow[end] - flow[end - k] for k in LAGS])
        scores.append(rolling_forecast(x, rng.normal(size=len(end)))[0])
    return float(np.mean(scores))


# --- Averages and error bars ----------------------------------------------

def average(scores: pd.DataFrame, column: str) -> dict:
    """The plain average over all stock-windows. The error bar treats each DAY as one observation,

    because windows on one day share the same market and are not independent.
    """
    s = scores.dropna(subset=[column])
    by_day = s.groupby("day")[column].mean()
    half = stats.t.ppf(0.975, len(by_day) - 1) * by_day.std(ddof=1) / np.sqrt(len(by_day)) if len(by_day) > 1 else None
    return {"mean": 100 * s[column].mean(), "error": None if half is None else 100 * half, "sd": 100 * s[column].std(),
            "median": 100 * s[column].median(), "count": len(s), "dropped": len(scores) - len(s)}


CKS = ("Cont, Kukanov and Stoikov (2014), abstract", "https://ar5iv.labs.arxiv.org/html/1011.6402")
CCZ = "https://arxiv.org/pdf/2112.13213v3"
ALLOWED = 10  # points of R-squared, chosen before the first run: other stocks, other years


def write_results(bars: pd.DataFrame) -> None:
    ten, minute = ten_second_scores(bars), minutes(bars)
    one, ahead = minute_scores(minute), next_minute_scores(minute)
    days = sorted(bars.day.unique())
    data = f"Nasdaq ITCH, {bars.symbol.nunique()} stocks, days {', '.join(days)}"
    hours = "10:00 to 15:30, one line per stock and half hour"
    noise = 100 * noise_score()

    def entry(id, name, scores, column, paper, settings, extra="", allowed=ALLOWED):
        a = average(scores, column)
        note = (f"average of {a['count']} stock-windows, spread between them {a['sd']:.1f}, median {a['median']:.1f}; "
                f"{a['dropped']} left out; the error bar treats each of {len(days)} days as one observation")
        return results.result("order-flow", id, name, "R-squared", "percent", published=paper,
                              own=results.number(a["mean"], a["error"], note), better="match" if paper else "none",
                              allowed=allowed, data=data, settings=settings, why=extra)

    out = [
        entry("ofi-10s", "Same ten seconds, best price", ten, "all", results.published(65, *CKS),
              f"price change in cents over 10 seconds, {hours}"),
        entry("ofi-10s-still", "Same ten seconds, without the events that moved the price", ten, "still", None,
              "as above; the source says this lowers the score to between 35% and 60%"),
        entry("ofi-1m-best-in", "Same minute, best price, on the data that was fitted", one, "best_in",
              results.published(71.16, "Cont, Cucuringu and Zhang (2023), best level, in sample", CCZ),
              f"adjusted R-squared of one-minute log returns, {hours}"),
        entry("ofi-1m-best-out", "Same minute, best price, on the next half hour", one, "best_out",
              results.published(64.64, "Cont, Cucuringu and Zhang (2023), best level, out of sample", CCZ),
              f"line from one half hour, scored on the next, {hours}"),
        entry("ofi-1m-ten-in", "Same minute, ten levels, on the data that was fitted", one, "ten_in",
              results.published(87.14, "Cont, Cucuringu and Zhang (2023), integrated, in sample", CCZ),
              f"first principal component of ten levels, {hours}"),
        entry("ofi-1m-ten-out", "Same minute, ten levels, on the next half hour", one, "ten_out",
              results.published(83.83, "Cont, Cucuringu and Zhang (2023), integrated, out of sample", CCZ),
              f"component and line from one half hour, scored on the next, {hours}"),
        entry("ofi-next-minute", "Next minute, seven lags", ahead, "seven_lags",
              results.published(-37, "Cont, Cucuringu and Zhang (2023), Table 6, FPI[1], printed as -0.37 without a unit", CCZ),
              f"lags of 1 to 30 minutes, refitted each minute on the last 30; pure noise scores {noise:.1f} in this "
              "design, which is why -0.37 is read as a fraction and not as -0.37%",
              extra="Both numbers say the same thing: order flow does not predict the next minute. Ours is further below "
              "zero because the seven lags overlap and a line through 30 minutes is unstable. The paper does not say how it "
              "averages or if it trims outliers. With one lag instead of seven, see the next row."),
        entry("ofi-next-minute-one-lag", "Next minute, last minute's flow only", ahead, "one_lag", None,
              "one lag, refitted each minute on the last 30"),
    ]
    results.write("order-flow.json", out)

    by_stock = ten.groupby("symbol")[["all", "still"]].mean().join(
        one.groupby("symbol")[["best_in", "best_out", "ten_in", "ten_out"]].mean()).join(
        ahead.groupby("symbol")[["seven_lags", "one_lag"]].mean())
    by_time = one.groupby("window")[["best_in", "best_out", "ten_in", "ten_out"]].mean()
    # The first paper's model says: the slope is about 1 / (2 * depth), in cents per share.
    impact = ten.groupby("symbol").apply(lambda g: pd.Series(
        {"slope_times_depth": float(np.median(g.all_slope * g.depth))}), include_groups=False)
    results.write("curves/order-flow.json", {
        "data": data, "unit": "R-squared in percent",
        "by_stock": [{"symbol": s, **{k: round(100 * v, 2) for k, v in r.items()},
                      "slope_times_depth": round(float(impact.loc[s].iloc[0]), 4)} for s, r in by_stock.iterrows()],
        "by_half_hour": [{"start": f"{10 + int(w) // 2}:{30 * (int(w) % 2):02d}",
                          **{k: None if np.isnan(v) else round(100 * v, 2) for k, v in r.items()}}
                         for w, r in by_time.iterrows()]})
    for r in out:
        print(f"{r['id']:26} published {r['published'] and r['published']['value']}  own {r['own']['value']:.2f} "
              f"+- {r['own']['error']}  {r['status']}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("tables", nargs="+", type=pathlib.Path, help="YYYY-MM-DD.csv files from qb_flow, from 09:30 to 15:30")
    a = p.parse_args()
    write_results(pd.concat([pd.read_csv(t).assign(day=t.stem) for t in a.tables], ignore_index=True))


if __name__ == "__main__":
    main()
