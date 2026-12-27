#!/usr/bin/env python3
"""Compares the C++ model runner with PyTorch. Run it through scripts/bench_model.sh.

1. Decisions: the same windows through both. One different decision stops the script.
2. Time per prediction, one window at a time, on one thread of the same CPU, taking turns.
Writes results/model-runner.json.
"""
import argparse
import json
import os
import pathlib
import subprocess
import tempfile
import time

import numpy as np
import torch

from qb_models import export, results
from qb_models.mlplob import MLPLOB

ROOT = pathlib.Path(__file__).resolve().parents[1]
MODEL, ANSWERS = ROOT / "engine/models/fi2010.qbm", ROOT / "engine/models/fi2010.qbv"
PAPER = {"window": 384, "features": 144, "hidden": 40, "blocks": 3}  # the size that the paper used


def cpp(program: pathlib.Path, *args) -> dict:
    return json.loads(subprocess.run([program, *map(str, args)], check=True, capture_output=True, text=True).stdout)


def quantiles(micros: list[float]) -> dict:
    s = sorted(micros)
    return {"runs": len(s), **{k: s[int(q * (len(s) - 1))] for k, q in (("p50", 0.5), ("p99", 0.99), ("p999", 0.999))}}


@torch.inference_mode()
def time_torch(call, windows: torch.Tensor, runs: int) -> dict:
    for i in range(runs // 20 + 10):
        call(windows[i % len(windows)][None])
    micros = []
    for i in range(runs):
        x = windows[i % len(windows)][None]
        began = time.perf_counter_ns()
        call(x)
        micros.append((time.perf_counter_ns() - began) / 1000)
    return quantiles(micros)


def torch_versions(model: MLPLOB) -> dict:
    """The network with softmax, as PyTorch runs it, and compiled (PyTorch 2.16 has no torch.jit.trace any more)."""
    whole = torch.nn.Sequential(model, torch.nn.Softmax(dim=1)).eval()
    return {"PyTorch": whole, "PyTorch, compiled": torch.compile(whole)}


def compare_times(build: pathlib.Path, model: pathlib.Path, answers: pathlib.Path, runs: int, cpu: int) -> dict:
    ours = cpp(build / "bench/bench_model", model, answers, runs, cpu)
    network, header = export.read_model(model)
    head, tensors = export.read_container(answers, b"QBV1")
    rows = torch.from_numpy(export.normalise(tensors["rows"], header))
    size = header["config"]["window"]
    windows = torch.stack([rows[s:s + size] for s in head["starts"][:32]])
    names = {"plain": "C++, one number at a time", "AVX2": "C++, AVX2", "AVX-512": "C++, AVX-512"}
    out = {names[k]: v for k, v in ours.items()}
    for name, call in torch_versions(network).items():
        out[name] = time_torch(call, windows, runs)
    return out


def check_decisions(build: pathlib.Path, data: pathlib.Path, count: int, folder: pathlib.Path) -> tuple[dict, str]:
    """On many FI-2010 test windows where the data is here, or on the few in the repository."""
    if not (data / "test.npy").exists():
        return cpp(build / "apps/qb_predict", MODEL, f"--check={ANSWERS}"), "32 windows kept in the repository"
    from qb_models import fi2010
    network, header = export.read_model(MODEL)
    rows = fi2010.load(data)["test"][0]
    keep, starts = export.spread_windows(len(rows), network.config["window"], count, strips=20)
    answers = folder / "many.qbv"
    export.write_vectors(answers, MODEL, rows[keep], starts, "FI-2010 test days")
    found = cpp(build / "apps/qb_predict", MODEL, f"--check={answers}")
    x = export.normalise(rows[keep], header)
    one, many = export.predict(network, x, starts, 1), export.predict(network, x, starts, 64)
    found["torch_same_bits_in_groups"] = int((one == many).all(axis=1).sum())
    found["torch_same_decision_in_groups"] = int((one.argmax(1) == many.argmax(1)).sum())
    return found, "FI-2010 test days (Ntakaris et al. 2017), 20 stretches of neighbouring windows"


def write_paper_size(folder: pathlib.Path) -> tuple[pathlib.Path, pathlib.Path]:
    """The network of the paper with random weights. It predicts nothing, but the work is the same."""
    torch.manual_seed(1)
    n = PAPER["features"]
    model = folder / "paper.qbm"
    export.write_model(model, MLPLOB(**PAPER), [f"f{i}" for i in range(n)], np.zeros(n), np.ones(n), "nothing: random weights")
    rows = export.read_container(ANSWERS, b"QBV1")[1]["rows"]
    export.write_vectors(folder / "paper.qbv", model, rows, np.arange(32), "rows of FI-2010, for timing only")
    return model, folder / "paper.qbv"


def entries(found: dict, source: str, small: dict, paper: dict, settings: str) -> list[dict]:
    n = found["windows"]
    make = lambda id, name, metric, unit, value, note, better, data=source: results.result(
        "model-runner", f"model-runner-{id}", name, metric, unit, better=better,
        own=results.number(value, None, note), data=data, settings=settings)
    out = [
        make("same-decision", "C++ and PyTorch decide the same", "same decision", "percent",
             100 * found["same_decision"] / n, f"{found['same_decision']} of {n} windows", "higher"),
        make("largest-difference", "Largest difference between C++ and PyTorch in one probability", "difference",
             "millionths", 1e6 * found["largest_difference"], f"over {n} windows", "lower"),
        make("same-bits", "C++: one window alone or in a group of 64", "same bits", "percent",
             100 * found["same_bits_in_groups"] / n, f"{found['same_bits_in_groups']} of {n} windows", "higher"),
        make("memory", "Requests for memory while predicting", "requests", "requests",
             sum(v["memory_requests"] for k, v in {**small, **paper}.items() if "AVX" in k),
             "malloc and everything built on it, counted during the timing", "lower"),
    ]
    if "torch_same_bits_in_groups" in found:
        out.append(make("torch-same-bits", "PyTorch: one window alone or in a group of 64", "same bits", "percent",
                        100 * found["torch_same_bits_in_groups"] / n,
                        f"{found['torch_same_bits_in_groups']} of {n} windows; same decision in "
                        f"{found['torch_same_decision_in_groups']}", "higher"))
    small_data = "windows of FI-2010 rows from engine/models/fi2010.qbv; the trained model, window 128"
    paper_data = "the same rows; the paper's size (window 384), random weights"
    for size, table, data in (("small", small, small_data), ("paper", paper, paper_data)):
        for engine, t in table.items():
            for q, metric in (("p50", "median time"), ("p99", "99% are faster than"), ("p999", "99.9% are faster than")):
                if q == "p999" and t["runs"] < 1000:
                    continue  # too few runs to know
                short = engine.lower().replace("c++", "cpp").replace(",", "").replace(" ", "-")
                out.append(make(f"{size}-{short}-{q}", f"One prediction, {size} model: {engine}", metric, "microseconds",
                                t[q], f"{t['runs']} predictions", "lower", data))
    return out


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--build", type=pathlib.Path, default=ROOT / "build")
    p.add_argument("--data", type=pathlib.Path, default="/data/fi2010")
    p.add_argument("--windows", type=int, default=10_000, help="for the comparison of decisions")
    p.add_argument("--runs", type=int, default=5_000, help="timed predictions for each version")
    p.add_argument("--cpu", type=int, default=1)
    a = p.parse_args()
    os.sched_setaffinity(0, {a.cpu})
    torch.set_num_threads(1)
    load = os.getloadavg()[0]
    with tempfile.TemporaryDirectory() as t:
        folder = pathlib.Path(t)
        found, source = check_decisions(a.build, a.data, a.windows, folder)
        print("decisions:", found, flush=True)
        small = compare_times(a.build, MODEL, ANSWERS, a.runs, a.cpu)
        paper = compare_times(a.build, *write_paper_size(folder), a.runs, a.cpu)
    for title, table in (("small", small), ("paper size", paper)):
        for engine, v in table.items():
            print(f"{title:11}{engine:28}" + "".join(f"{q} {v[q]:10.0f} us   " for q in ("p50", "p99", "p999")))
    settings = (f"one thread, CPU {a.cpu}, PyTorch {torch.__version__}, softmax included, scaling of the input not; "
                f"load of the machine at the start: {load:.1f}")
    results.write("model-runner.json", entries(found, source, small, paper, settings))


if __name__ == "__main__":
    main()
