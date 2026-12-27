"""Price-move models on our own Nasdaq days, against a straight line, after costs.

Train on 8 to 12 December, choose settings on 16 December, test once on 17 and 18.
  tune    trains every model for every stock and writes frozen.json with all choices
  final   opens the two test days, once, with exactly what is frozen
  demo    trains the small public model on made-up days only

Rows come from qb_dataset (engine/include/qb/flow/flow_rows.hpp), one for every ten
changes of the book. The rule that decides whether the network stays is in `verdict`,
and in docs/decisions/model-keep-or-drop.md. Both were written before the test.
"""
import argparse
import datetime
import hashlib
import json
import pathlib

import numpy as np
import torch
from sklearn.linear_model import LogisticRegression

from . import export, results
from .mlplob import MLPLOB
from .scoring import confusion, f1_error, macro_f1
from .train import Settings, Windows, fit, scores

TRAIN = ("2025-12-08", "2025-12-09", "2025-12-10", "2025-12-11", "2025-12-12")
CHOOSE = ("2025-12-16",)
TEST = ("2025-12-17", "2025-12-18")
STOCKS = ("CSCO", "INTC", "BAC", "PFE", "MSFT")  # four with a spread of about one cent, one with about five
HORIZONS = (10, 50, 100)  # rows ahead
SMOOTH = 10               # rows in each average of the label
WINDOW, HIDDEN, BLOCKS = 128, 32, 2
SHARE = 0.10              # each model speaks up on its most certain tenth of the rows
NETWORK = Settings(round_windows=65_536, max_rounds=8, patience=2)

BOOK = 40  # book columns; then mid_change, three order flows, signed trades, time gap
SIGNED = [40, 41, 42, 43, 44]


def names() -> list[str]:
    """The same list as row_feature_names() in C++; a test compares the two."""
    book = [f"{kind}_{m}" for m in range(1, 11) for kind in ("ask_distance", "ask_size", "bid_distance", "bid_size")]
    return book + ["mid_change", "flow_level_1", "flow_levels_2_5", "flow_levels_6_10", "signed_trades", "time_gap"]


def read_rows(path: pathlib.Path) -> np.ndarray:
    head = np.fromfile(path, np.uint8, 16)
    if head[:4].tobytes() != b"QBS1":
        raise ValueError(f"{path} is not a file of qb_dataset")
    features, count = int(head[4:8].view("<u4")[0]), int(head[8:16].view("<u8")[0])
    rows = np.fromfile(path, [("ts", "<u8"), ("bid", "<i4"), ("ask", "<i4"), ("x", "<f4", (features,))], offset=16)
    if len(rows) != count:
        raise ValueError(f"{path} was cut off")
    return rows


# --- Labels ---------------------------------------------------------------

def smooth_change(mid: np.ndarray, horizon: int) -> np.ndarray:
    """Average price around the horizon against the average price up to now, as a share.

    For row t: mean of mid[t+h-k+1 .. t+h] over mean of mid[t-k+1 .. t], minus 1, with k = min(SMOOTH, h).
    Not a number where one of the averages does not fit into the day.
    """
    k = min(SMOOTH, horizon)
    out = np.full(len(mid), np.nan)
    if len(mid) >= k + horizon:
        total = np.concatenate([[0], np.cumsum(mid - mid[0])])
        mean = mid[0] + (total[k:] - total[:-k]) / k  # mean[i] ends at row i + k - 1
        out[k - 1:len(mid) - horizon] = mean[horizon:] / mean[:-horizon] - 1
    return out


def to_labels(change: np.ndarray, threshold: float) -> np.ndarray:
    """0 up, 1 flat, 2 down."""
    return np.where(change > threshold, 0, np.where(change < -threshold, 2, 1))


# --- One stock, some days -------------------------------------------------

class Stock:
    """The rows of one stock over some days. No window ever runs from one day into the next."""

    def __init__(self, folder: pathlib.Path, symbol: str, days):
        parts = [read_rows(folder / d / f"{symbol}.qbs") for d in days]
        self.x = np.concatenate([p["x"] for p in parts])
        self.mids = [(p["bid"].astype(np.float64) + p["ask"]) / 200 for p in parts]  # cents
        self.half_spread = np.concatenate([(p["ask"] - p["bid"]) / 200 for p in parts])
        self.lengths = [len(p) for p in parts]
        self.offsets = np.concatenate([[0], np.cumsum(self.lengths)[:-1]]).astype(int)

    def view(self, horizon: int) -> dict[str, np.ndarray]:
        """For every row with a full window behind it and a known future: its number, label input, move and day."""
        rows, change, move, day = [], [], [], []
        for d, (mid, offset) in enumerate(zip(self.mids, self.offsets)):
            c = smooth_change(mid, horizon)
            at = np.arange(WINDOW - 1, len(mid) - horizon)
            rows.append(offset + at), change.append(c[at]), move.append(mid[at + horizon] - mid[at])
            day.append(np.full(len(at), d))
        out = {k: np.concatenate(v) for k, v in dict(rows=rows, change=change, move=move, day=day).items()}
        return out | {"half_spread": self.half_spread[out["rows"]]}

    def line_inputs(self) -> np.ndarray:
        """What the straight line sees: order flow summed over the last 1 to 100 rows, and who waits at the front."""
        out = []
        for length, offset in zip(self.lengths, self.offsets):
            x = self.x[offset:offset + length].astype(np.float64)
            total = np.concatenate([np.zeros((1, len(SIGNED))), np.cumsum(x[:, SIGNED], axis=0)])
            end = np.arange(1, length + 1)
            sums = [total[end] - total[np.maximum(end - k, 0)] for k in (1, 5, 20, 50, 100)]
            asks, bids = x[:, 1:BOOK:4], x[:, 3:BOOK:4]
            waiting = [(bids[:, :1] - asks[:, :1]), (bids[:, :5] - asks[:, :5]).sum(axis=1, keepdims=True),
                       (bids - asks).sum(axis=1, keepdims=True), x[:, [0]]]
            out.append(np.concatenate(sums + waiting, axis=1))
        return np.concatenate(out).astype(np.float32)


# --- Money ----------------------------------------------------------------

def certainty(p: np.ndarray) -> np.ndarray:
    """Chance of up minus chance of down: the sign says which way, the size how sure."""
    return p[:, 0] - p[:, 2]


def after_costs(sure: np.ndarray, cut: float, view: dict[str, np.ndarray]) -> dict:
    """What an average signal earns, in cents per share, against the half spread it pays to get in.

    This uses the real mid price at the horizon, not the smoothed one that the label uses.
    Getting out again and fees are not charged, so the truth is worse than this.
    """
    on = np.abs(sure) > cut
    if not on.any():
        return {"signals": 0, "move": 0.0, "half_spread": 0.0, "after": 0.0, "by_day": {}}
    after = np.sign(sure[on]) * view["move"][on] - view["half_spread"][on]
    return {"signals": int(on.sum()), "move": float(np.mean(np.sign(sure[on]) * view["move"][on])),
            "half_spread": float(view["half_spread"][on].mean()), "after": float(after.mean()),
            "by_day": {int(d): float(after[view["day"][on] == d].mean()) for d in np.unique(view["day"][on])}}


def verdict(network: dict[str, dict], line: dict[str, dict]) -> dict:
    """Keep the network or drop it. Written down before the test days were opened.

    Keep it only if, averaged over the stocks and in half spreads, one signal of the network
    (1) earns more after costs than one of the straight line on EVERY test day, and
    (2) earns more than nothing after costs over all test days together.
    """
    in_half_spreads = lambda r, value: value / r["half_spread"] if r["signals"] else 0.0
    mean = lambda side, pick: float(np.mean([in_half_spreads(r, pick(r)) for r in side.values()]))
    days = sorted({d for r in network.values() for d in r["by_day"]} | {d for r in line.values() for d in r["by_day"]})
    gap = [mean(network, lambda r: r["by_day"].get(d, 0.0)) - mean(line, lambda r: r["by_day"].get(d, 0.0)) for d in days]
    earns = mean(network, lambda r: r["after"])
    return {"keep_network": bool(all(g > 0 for g in gap) and earns > 0), "network_after_costs": earns,
            "line_after_costs": mean(line, lambda r: r["after"]), "network_minus_line_by_day": gap}


# --- Training and choosing ------------------------------------------------

def softmax(z: np.ndarray) -> np.ndarray:
    e = np.exp(z - z.max(axis=1, keepdims=True))
    return e / e.sum(axis=1, keepdims=True)


def pooled(stocks: list[Stock], scales: list, thresholds: list[float], horizon: int) -> Windows:
    """The windows of several stocks in one table, each stock on its own scale and with its own threshold."""
    x, starts, labels, offset = [], [], [], 0
    for stock, (mean, std), threshold in zip(stocks, scales, thresholds, strict=True):
        view = stock.view(horizon)
        x.append((stock.x - mean) / std)
        starts.append(offset + view["rows"] - WINDOW + 1)
        labels.append(to_labels(view["change"], threshold))
        offset += len(stock.x)
    return Windows(torch.from_numpy(np.concatenate(x)), torch.from_numpy(np.concatenate(starts)),
                   torch.from_numpy(np.concatenate(labels)), WINDOW)


def standard(x: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    mean, std = x.mean(axis=0, dtype=np.float64), x.std(axis=0, dtype=np.float64)
    return mean.astype(np.float32), np.where(std < 1e-6, 1, std).astype(np.float32)


def new_network() -> MLPLOB:
    torch.manual_seed(NETWORK.seed)
    return MLPLOB(WINDOW, len(names()), HIDDEN, BLOCKS)


def train_line(x: np.ndarray, labels: np.ndarray) -> dict:
    mean, std = standard(x)
    m = LogisticRegression(alpha=10.0, max_iter=500).fit((x - mean) / std, labels)
    return {"mean": mean, "std": std, "weights": m.coef_.astype(np.float32), "bias": m.intercept_.astype(np.float32)}


def line_chances(line: dict, x: np.ndarray) -> np.ndarray:
    return softmax((x - line["mean"]) / line["std"] @ line["weights"].T + line["bias"])


def score(p: np.ndarray, labels: np.ndarray, cut: float, view: dict) -> dict:
    guess = p.argmax(axis=1)
    counts = confusion(labels, guess)
    return {"f1": float(macro_f1(counts)), "f1_error": f1_error(labels, guess), "rows": len(labels),
            "confusion": counts.tolist(), **after_costs(certainty(p), cut, view)}


def digest(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def half_threshold(stock: Stock, horizon: int) -> float:
    """Half the average size of a change, as in the paper's code. It makes three classes of similar size."""
    return float(np.abs(stock.view(horizon)["change"]).mean() / 2)


def tune(data: pathlib.Path, out: pathlib.Path, symbols) -> dict:
    """Fits on the training days, scores on 16 December, and picks one horizon for all stocks.

    One network learns from all stocks together, because one stock alone has too few rows.
    Each stock has its own straight line, its own scale and its own threshold.
    """
    train, choose = ([Stock(data, s, days) for s in symbols] for days in (TRAIN, CHOOSE))
    scales = [standard(s.x) for s in train]
    table = {}
    for h in HORIZONS:
        folder = out / f"h{h}"
        done = folder / "tuned.json"
        if done.exists():
            table[h] = json.loads(done.read_text())
            continue
        thresholds = [half_threshold(s, h) for s in train]
        network = new_network()
        learn, check = pooled(train, scales, thresholds, h), pooled(choose, scales, thresholds, h)
        print(f"--- {h} rows ahead, {len(learn)} windows", flush=True)
        log = fit(network, learn, check, NETWORK, folder)
        table[h] = {"horizon": h, "log": log, "stocks": {}}
        for symbol, seen, unseen, (mean, std), threshold in zip(symbols, train, choose, scales, thresholds):
            past, now = seen.view(h), unseen.view(h)
            line = train_line(seen.line_inputs()[past["rows"]], to_labels(past["change"], threshold))
            np.savez(folder / f"{symbol}-line.npz", **line)
            export.write_model(folder / f"{symbol}.qbm", network, names(), mean, std,
                               f"Nasdaq ITCH, {', '.join(symbols)}, {TRAIN[0]} to {TRAIN[-1]}, {h} rows ahead; scale of {symbol}")
            truth = to_labels(now["change"], threshold)
            chances = {"line": line_chances(line, unseen.line_inputs()[now["rows"]]),
                       "network": network_chances(folder / f"{symbol}.qbm", unseen, now, truth)}
            entry = {"threshold": threshold}
            for name, p in chances.items():
                cut = float(np.quantile(np.abs(certainty(p)), 1 - SHARE))
                entry[name] = {"cut": cut, **score(p, truth, cut, now)}
            table[h]["stocks"][symbol] = entry
            print(symbol, {n: [round(entry[n][k], 3) for k in ("f1", "move", "half_spread")] for n in chances}, flush=True)
        done.write_text(json.dumps(table[h], indent=1))
    # The horizon where the better of the two models earns most after costs on 16 December.
    earned = {}
    for h in HORIZONS:
        of = {m: {s: e[m] for s, e in table[h]["stocks"].items()} for m in ("line", "network")}
        v = verdict(of["network"], of["line"])
        earned[h] = {"line": v["line_after_costs"], "network": v["network_after_costs"]}
    best = max(earned, key=lambda h: max(earned[h].values()))
    folder = out / f"h{best}"
    frozen = {"horizon": best, "after_costs_on_16_december": {str(h): v for h, v in earned.items()},
              "models": {s: {"threshold": e["threshold"], "line_cut": e["line"]["cut"], "network_cut": e["network"]["cut"],
                             "line_sha256": digest(folder / f"{s}-line.npz"), "network_sha256": digest(folder / f"{s}.qbm")}
                         for s, e in table[best]["stocks"].items()}}
    (out / "frozen.json").write_text(json.dumps(frozen, indent=1))
    print("frozen:", json.dumps(frozen["after_costs_on_16_december"]), "horizon", best, flush=True)
    return frozen


def network_chances(path: pathlib.Path, stock: Stock, view: dict, labels: np.ndarray) -> np.ndarray:
    """Reads the exported file, so what is scored is what would run live."""
    network, header = export.read_model(path)
    rows = torch.from_numpy(export.normalise(stock.x, header))
    return softmax(scores(network, Windows(rows, torch.from_numpy(view["rows"] - WINDOW + 1), torch.from_numpy(labels), WINDOW)))


# --- The one test ---------------------------------------------------------

def claim_final_run(marker: pathlib.Path, again: str | None) -> None:
    """The test days may be used once. A second run needs a reason, and the reason is kept."""
    past = json.loads(marker.read_text()) if marker.exists() else []
    if past and not again:
        raise SystemExit(f"The final run was done on {past[-1]['when']}. To repeat it, give --again='why'; it is logged.")
    past.append({"when": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
                 "code": results.commit(), "why": again or "first run"})
    marker.parent.mkdir(parents=True, exist_ok=True)
    marker.write_text(json.dumps(past, indent=1))


def open_claim(marker: pathlib.Path) -> list[dict]:
    """The runs so far. Stops when nobody claimed this run, or when the last claim has its score."""
    past = json.loads(marker.read_text()) if marker.exists() else []
    if not past or "scored" in past[-1]:
        raise SystemExit("claim the final run first: scripts/train_own_days.sh --final does both")
    return past


def apply_frozen(data: pathlib.Path, out: pathlib.Path, days) -> dict:
    """Scores the frozen models on `days`. Nothing is fitted or chosen here."""
    frozen = json.loads((out / "frozen.json").read_text())
    h, scored = frozen["horizon"], {"line": {}, "network": {}}
    folder = out / f"h{h}"
    for symbol, m in frozen["models"].items():
        line_file, network_file = folder / f"{symbol}-line.npz", folder / f"{symbol}.qbm"
        if digest(network_file) != m["network_sha256"] or digest(line_file) != m["line_sha256"]:
            raise SystemExit(f"the model of {symbol} is not the frozen one")
        stock = Stock(data, symbol, days)
        view = stock.view(h)
        y = to_labels(view["change"], m["threshold"])
        with np.load(line_file) as f:
            line = dict(f)
        p = {"line": line_chances(line, stock.line_inputs()[view["rows"]]),
             "network": network_chances(network_file, stock, view, y)}
        for name, chances in p.items():
            scored[name][symbol] = score(chances, y, m[f"{name}_cut"], view)
    return {"horizon": h, **scored, "verdict": verdict(scored["network"], scored["line"])}


QUESTION = "Does the network beat the straight line after costs?"
TITLES = {"line": "Straight line on order flow, one per stock", "network": f"Small MLPLOB, window {WINDOW}, one for all stocks"}


def write_waiting() -> None:
    """Until the final run there is no score, and the results file says so."""
    ids = {"own-days-verdict": (QUESTION, "1 = keep it, 0 = drop it", "yes or no")}
    for name, title in TITLES.items():
        ids[f"own-days-f1-{name}"] = f"{title}: up, flat or down", "macro F1", "percent"
        ids[f"own-days-cost-{name}"] = f"{title}: average signal after paying half the spread", "earned per signal", "half spreads"
    why = f"All choices are frozen. The one test needs both days, {TEST[0]} and {TEST[1]}: scripts/train_own_days.sh --final"
    results.write("own-days.json", [results.result("own-days", i, *text, data="", settings="", why=why) for i, text in ids.items()])


def write_results(r: dict, days) -> None:
    h, stocks = r["horizon"], ", ".join(r["line"])
    data = f"Nasdaq ITCH, {stocks}, tested on {' and '.join(days)}"
    settings = (f"trained on {TRAIN[0]} to {TRAIN[-1]}, settings chosen on {CHOOSE[0]}, a row every 10 book changes, "
                f"{h} rows ahead, seed {NETWORK.seed}")
    entries = []
    for name, title in TITLES.items():
        s = list(r[name].values())
        f1 = np.mean([v["f1"] for v in s])
        error = np.sqrt(np.sum([v["f1_error"] ** 2 for v in s])) / len(s)
        note = "average of the stocks: " + ", ".join(f"{k} {v['f1']:.1f}" for k, v in r[name].items())
        entries.append(results.result("own-days", f"own-days-f1-{name}", f"{title}: up, flat or down", "macro F1", "percent",
                                      own=results.number(f1, error, note), data=data, settings=settings))
        v = r["verdict"][f"{name}_after_costs"]
        note = "after minus before = one half spread; by stock, move against half spread in cents: " + ", ".join(
            f"{k} {x['move']:.3f} against {x['half_spread']:.3f}" for k, x in r[name].items())
        entries.append(results.result("own-days", f"own-days-cost-{name}", f"{title}: average signal after paying half the spread",
                                      "earned per signal", "half spreads", own=results.number(v, None, note), data=data,
                                      settings=settings + f"; signals: the most certain {SHARE:.0%}, cut set on {CHOOSE[0]}"))
    kept = r["verdict"]["keep_network"]
    entries.append(results.result(
        "own-days", "own-days-verdict", QUESTION, "1 = keep it, 0 = drop it", "yes or no",
        better="none", own=results.number(int(kept), None, "network minus line on each test day, in half spreads: "
                                          + ", ".join(f"{g:+.3f}" for g in r["verdict"]["network_minus_line_by_day"])),
        data=data, settings=settings))
    results.write("own-days.json", entries)


# --- Made-up days ---------------------------------------------------------

def demo(data: pathlib.Path, out: pathlib.Path, models: pathlib.Path) -> None:
    """The model of the public site. It never saw a real price."""
    h, cfg = 10, Settings(round_windows=65_536, max_rounds=8, patience=2)
    folders = sorted(p.name for p in data.iterdir() if p.is_dir())
    kept = {"train": folders[:-2], "val": folders[-2:-1], "test": folders[-1:]}
    # One model for all three invented stocks. Each has its own threshold, because their prices differ so much.
    parts = {k: [Stock(data, s, days) for s in ("ACME", "BOLT", "CRUX")] for k, days in kept.items()}
    scale = standard(np.concatenate([s.x for s in parts["train"]]))
    thresholds = [half_threshold(s, h) for s in parts["train"]]
    sets = {k: pooled(stocks, [scale] * 3, thresholds, h) for k, stocks in parts.items()}
    network = new_network()
    fit(network, sets["train"], sets["val"], cfg, out / "demo")
    truth = sets["test"].labels.numpy()
    f1 = float(macro_f1(confusion(truth, scores(network, sets["test"]).argmax(1))))
    always = max(float(macro_f1(confusion(truth, np.full_like(truth, k)))) for k in range(3))
    print(f"made-up test day: macro F1 {f1:.1f}; always the same answer: {always:.1f}", flush=True)
    export.write_model(models / "demo.qbm", network, names(), *scale,
                       f"made-up days only (le::demo::make_day), {h} rows ahead, a row every 10 book changes; "
                       f"macro F1 {f1:.1f} on a made-up day it never saw")
    rows = parts["test"][0].x
    keep, starts = export.spread_windows(len(rows), WINDOW, 32)
    export.write_vectors(models / "demo.qbv", models / "demo.qbm", rows[keep], starts, "a made-up day (le::demo::make_day)")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("command", choices=("tune", "final", "demo"))
    p.add_argument("--data", type=pathlib.Path, default="/data/own-days/rows")
    p.add_argument("--out", type=pathlib.Path, default="/data/models/own-days")
    p.add_argument("--models", type=pathlib.Path, default="engine/models")
    p.add_argument("--stocks", default=",".join(STOCKS))
    p.add_argument("--threads", type=int, default=2)
    p.add_argument("--claim", action="store_true", help="only write the marker of the final run, then stop")
    p.add_argument("--again", help="why the final run is repeated")
    a = p.parse_args()
    torch.set_num_threads(a.threads)
    if a.command == "demo":
        demo(a.data, a.out, a.models)
    elif a.command == "tune":
        tune(a.data, a.out, a.stocks.split(","))
        write_waiting()
    elif a.claim:
        claim_final_run(a.out / "FINAL_RUN.json", a.again)
    else:
        past = open_claim(a.out / "FINAL_RUN.json")
        r = apply_frozen(a.data, a.out, TEST)
        (a.out / "final.json").write_text(json.dumps(r, indent=1))
        past[-1]["scored"] = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")
        (a.out / "FINAL_RUN.json").write_text(json.dumps(past, indent=1))
        write_results(r, TEST)
        print(json.dumps(r["verdict"], indent=1))


if __name__ == "__main__":
    main()
