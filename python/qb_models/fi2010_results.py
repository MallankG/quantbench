"""Puts our FI-2010 scores next to the published ones: results/fi-2010.json."""
import argparse
import json
import pathlib

import numpy as np

from . import results
from .fi2010 import HORIZONS, group_check, load

LOBCAST = ("Prata et al. (2023), LOBCAST, re-run on FI-2010", "https://arxiv.org/pdf/2308.01915")
BERTI = ("Berti and Kasneci (2025), FI-2010 table", "https://arxiv.org/html/2502.15757v3")
PUBLISHED = {
    # DeepLOB: the numbers from the study that ran 15 models again, not the original claims.
    # The 2025 paper prints the same values. MLPLOB: the authors' own; nobody re-ran it that we know of.
    "deeplob": (LOBCAST, {10: 71.1, 20: 62.4, 30: 70.8, 50: 75.4, 100: 77.6}),
    "mlplob": (BERTI, {10: 81.64, 20: 84.88, 50: 91.39, 100: 92.62}),
}
DEEPLOB_AVERAGE = 71.4  # over all five horizons, same study
TITLES = {"mlplob": "MLPLOB", "deeplob": "DeepLOB", "logistic": "Straight line (logistic), newest row only",
          "mlplob-small": "MLPLOB with a window of 128 rows instead of 384 (the model that runs in C++)"}
ALLOWED = 3.0  # points of F1 below the published number, chosen before the first test score
DATA = "FI-2010 (Ntakaris et al. 2017, CC BY 4.0), z-score, no auctions; train on days 1 to 7, test on days 8 to 10"
WHY_NOT = "Not trained: no GPU, and one run takes hours on this shared CPU."


def settings_of(r: dict) -> str:
    if r["model"] == "logistic":
        return f"144 features of the newest row, {r['iterations']} steps"
    s, rounds = r["log"]["settings"], r["log"]["rounds"]
    seen = sum(e["windows"] for e in rounds)
    begin = f"; began with its own weights for {r['begin_from']} events ahead" if r.get("begin_from") else ""
    return (f"window {r['window']}, {r['features']} features, {r['parameters']:,} weights, Adam at {s['lr']:g}, groups of "
            f"{s['batch']}, seed {s['seed']}; {len(rounds)} rounds of {s['round_windows']:,} random windows ({seen:,} in all, "
            f"about {seen / 203_000:.1f} passes), best round by validation loss{begin}; CPU only; full test set of {r['test_windows']:,} windows")


def entries(runs: dict[tuple[str, int], dict]) -> list[dict]:
    out = []
    for model in TITLES:
        source, numbers = PUBLISHED.get(model, (None, {}))
        for h in HORIZONS:
            r = runs.get((model, h))
            if r is None and model == "mlplob-small":
                continue  # an extra of ours, trained for one horizon only
            common = dict(data=DATA, allowed=ALLOWED,
                          published=results.published(numbers[h], *source) if h in numbers else None)
            name = f"{TITLES[model]}, {h} events ahead"
            if r is None:
                out.append(results.result("fi-2010", f"fi2010-{model}-{h}", name, "macro F1", "percent", settings="",
                                          why=WHY_NOT, **common))
                continue
            note = "one seed; the error bar covers the choice of test rows, not another seed"
            why = "" if model == "logistic" else "One seed and far fewer training steps than the source."
            out.append(results.result("fi-2010", f"fi2010-{model}-{h}", name, "macro F1", "percent",
                                      reproduced=results.number(r["f1"], r["f1_error"], note), settings=settings_of(r), **common))
            if out[-1]["status"] == "missed":
                out[-1]["why"] += " " + why
    deep = [runs.get(("deeplob", h)) for h in HORIZONS]
    complete = all(deep)
    out.append(results.result(
        "fi-2010", "fi2010-deeplob-average", "DeepLOB, average of all five distances", "macro F1", "percent", data=DATA,
        published=results.published(DEEPLOB_AVERAGE, *LOBCAST), allowed=ALLOWED,
        reproduced=results.number(np.mean([r["f1"] for r in deep]), None, "average of the five rows above") if complete else None,
        settings="see the five rows", why="" if complete else "Needs all five distances. " + WHY_NOT))
    return out


def group_entry(checks: dict[str, dict]) -> dict:
    """The grouping trap: a network can give other answers when rows are scored in other groups."""
    windows, changed = sum(c["windows"] for c in checks.values()), sum(c["changed"] for c in checks.values())
    note = "; ".join(f"{k}: largest difference of a score {c['largest_difference']:.1g}" for k, c in checks.items())
    return results.result("fi-2010", "fi2010-group-size", "Decisions that change between groups of 1 and 64 windows",
                          "changed decisions", f"of {windows:,}", better="lower", own=results.number(changed, None, note),
                          data=DATA, settings="PyTorch, 32-bit numbers, windows spread evenly over the test days")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--data", type=pathlib.Path, default="/data/fi2010")
    p.add_argument("--out", type=pathlib.Path, default="/data/models/fi2010")
    a = p.parse_args()
    runs = {(r["model"], r["horizon"]): r for r in (json.loads(f.read_text()) for f in sorted(a.out.glob("*-h*.json")))}
    data = load(a.data)
    out = entries(runs)
    out.append(group_entry({f"{m}, {h} events": group_check(a.out, m, h, data)
                            for m, h in sorted(runs) if m != "logistic" and h == 10}))
    results.write("fi-2010.json", out)
    results.write("curves/fi-2010.json", {
        "data": DATA, "unit": "macro F1 on the validation part, in percent, after each round of training",
        "runs": [{"model": m, "horizon": h, "test_f1": round(r["f1"], 2), "test_confusion": r["confusion"],
                  "val_f1": [round(e["val_f1"], 2) for e in r["log"]["rounds"]],
                  "val_loss": [round(e["val_loss"], 4) for e in r["log"]["rounds"]]}
                 for (m, h), r in sorted(runs.items()) if "log" in r]})
    for r in out:
        got = r["reproduced"] or r["own"]
        print(f"{r['id']:28} published {r['published'] and r['published']['value']}  "
              f"ours {got and round(got['value'], 2)} +- {got and got['error']}  {r['status']}")


if __name__ == "__main__":
    main()
