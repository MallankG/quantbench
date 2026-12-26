"""FI-2010, the public model test: five Finnish stocks, ten days in June 2010.

Data: Ntakaris, Magris, Kanniainen, Gabbouj and Iosifidis (2017), CC BY 4.0,
https://ar5iv.labs.arxiv.org/html/1705.03233. The z-score version without auctions, in its usual
split: train on days 1 to 7, test on days 8, 9 and 10. As in both source studies, the
last 20% of the training rows are the validation part, and windows run over the joins
between stocks and days, because the files do not say where those joins are.
"""
import argparse
import dataclasses
import json
import pathlib
import time

import numpy as np
import torch
from sklearn.linear_model import LogisticRegression

from .deeplob import DeepLOB
from .mlplob import MLPLOB
from .scoring import confusion, f1_error, macro_f1
from .train import Settings, Windows, fit, scores

HORIZONS = (10, 20, 30, 50, 100)  # events ahead; the files keep one row for every 10 events
LABELS = ("up", "flat", "down")   # 1, 2, 3 in the files
FEATURES = 144                    # the first 40 are ten levels of ask price, ask size, bid price, bid size
MODELS = {
    # name: (build, window, features, settings)
    "mlplob": (lambda: MLPLOB(384, FEATURES), 384, FEATURES, Settings(round_windows=32_768, max_rounds=30, patience=3)),
    "mlplob-small": (lambda: MLPLOB(128, FEATURES), 128, FEATURES, Settings(max_rounds=10)),
    # The source study trains DeepLOB for 100 epochs at a learning rate of 0.01 (with a huge
    # Adam epsilon of 1 in the public code). We cannot afford that many, so: ordinary Adam at 0.001.
    # 32-bit numbers, because it reads the prices as they are, and in 16 bits most asks and bids become equal.
    "deeplob": (DeepLOB, 100, 40, Settings(lr=1e-3, max_rounds=16, patience=6, halve_after=3, short_numbers=False)),
}


def load(raw: pathlib.Path) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """Rows (float32) and labels 0, 1, 2 for train, val and test. Text is parsed once, then cached."""
    out = {}
    for part, days in (("Train", (7,)), ("Test", (7, 8, 9))):
        cache = raw / f"{part.lower()}.npy"
        if not cache.exists():
            columns = []
            for day in days:
                with open(raw / f"{part}_Dst_NoAuction_ZScore_CF_{day}.txt") as f:
                    columns.append(np.stack([np.array(line.split(), dtype=np.float32) for line in f]))
            np.save(cache, np.concatenate(columns, axis=1).T)
        table = np.load(cache)
        out[part.lower()] = table[:, :FEATURES], table[:, FEATURES:].astype(np.int64) - 1
    x, y = out["train"]
    cut = int(len(x) * 0.8)
    out["train"], out["val"] = (x[:cut], y[:cut]), (x[cut:], y[cut:])
    return out


def windows(part: tuple[np.ndarray, np.ndarray], horizon: int, size: int, features: int) -> Windows:
    x, y = part
    starts = np.arange(len(x) - size + 1)
    return Windows(torch.from_numpy(x[:, :features].copy()), torch.from_numpy(starts),
                   torch.from_numpy(y[size - 1:, HORIZONS.index(horizon)].copy()), size)


def report(truth: np.ndarray, guess: np.ndarray) -> dict:
    counts = confusion(truth, guess)
    return {"f1": float(macro_f1(counts)), "f1_error": f1_error(truth, guess),
            "accuracy": float(100 * np.trace(counts) / counts.sum()), "test_windows": len(truth),
            "confusion": counts.tolist()}


def group_check(folder: pathlib.Path, name: str, horizon: int, data: dict, count: int = 4096) -> dict:
    """Scores the same test windows one at a time and 64 at a time. The decisions must not change."""
    build, size, features, _ = MODELS[name]
    model = build()
    model.load_state_dict(torch.load(folder / f"{name}-h{horizon}" / "best.pt", weights_only=True)["weights"])
    test = windows(data["test"], horizon, size, features)
    some = test.every(len(test) // count)
    alone, together = scores(model, some, batch=1), scores(model, some, batch=64)
    return {"windows": len(some), "changed": int((alone.argmax(1) != together.argmax(1)).sum()),
            "largest_difference": float(np.abs(alone - together).max())}


def run_network(name: str, horizon: int, data: dict, out: pathlib.Path, begin_from: int | None = None) -> dict:
    """`begin_from`: start with the weights that this network learned for another horizon.

    That costs a third of the time. It is not peeking: those weights, too, saw only the training days.
    """
    build, size, features, cfg = MODELS[name]
    folder = out / f"{name}-h{horizon}"
    torch.manual_seed(cfg.seed)
    model = build()
    if begin_from:
        model.load_state_dict(torch.load(out / f"{name}-h{begin_from}" / "best.pt", weights_only=True)["weights"])
        cfg = dataclasses.replace(cfg, max_rounds=10)
    began = time.time()
    log = fit(model, windows(data["train"], horizon, size, features),
              windows(data["val"], horizon, size, features), cfg, folder)
    torch.save({"config": model.config, "weights": model.state_dict()}, folder / "best.pt")
    test = windows(data["test"], horizon, size, features)
    guess = scores(model, test).argmax(1)
    return {"model": name, "horizon": horizon, "begin_from": begin_from, "window": size, "features": features,
            "parameters": sum(p.numel() for p in model.parameters()),
            "minutes": round((time.time() - began) / 60, 1), **report(test.labels.numpy(), guess), "log": log}


def run_logistic(horizon: int, data: dict) -> dict:
    """The straight-line baseline: it sees only the newest row, all 144 features."""
    column = HORIZONS.index(horizon)
    x, y = data["train"]
    model = LogisticRegression(alpha=1.0, max_iter=300).fit(x, y[:, column])
    tx, ty = data["test"]
    return {"model": "logistic", "horizon": horizon, "window": 1, "features": FEATURES,
            "parameters": int(model.coef_.size + model.intercept_.size),
            "iterations": int(model.n_iter_.max()), **report(ty[:, column], model.predict(tx).astype(np.int64))}


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--data", type=pathlib.Path, default="/data/fi2010")
    p.add_argument("--out", type=pathlib.Path, default="/data/models/fi2010")
    p.add_argument("--threads", type=int, default=3)
    p.add_argument("runs", nargs="+", help="model:horizon, or model:horizon:other to start from the weights of another horizon")
    a = p.parse_args()
    torch.set_num_threads(a.threads)
    data = load(a.data)
    a.out.mkdir(parents=True, exist_ok=True)
    for run in a.runs:
        name, horizon, *begin_from = run.split(":")
        target = a.out / f"{name}-h{horizon}.json"
        if target.exists():
            print(f"{target} is already there", flush=True)
            continue
        print(f"--- {run}", flush=True)
        result = run_logistic(int(horizon), data) if name == "logistic" else run_network(
            name, int(horizon), data, a.out, *map(int, begin_from))
        target.write_text(json.dumps(result, indent=1))
        print({k: result[k] for k in ("model", "horizon", "f1", "f1_error")}, flush=True)


if __name__ == "__main__":
    main()
