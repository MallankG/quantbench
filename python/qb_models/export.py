"""Writes a trained MLPLOB for the C++ runner, and the answers the runner must repeat.

NAME.qbm   the model, in the format of docs/CONTRACTS.md, section 5
NAME.qbv   test vectors in the same container, with "QBV1" in front: some rows, the first
           row of each test window, and PyTorch's exact float32 outputs for these windows

Windows overlap, so a vector file keeps one table of rows and the first row of each
window. That is why a few dozen windows fit in a small file.
"""
import argparse
import json
import pathlib
import struct

import numpy as np
import torch

from .mlplob import MLPLOB

ALIGN = 64
LABELS = ["up", "flat", "down"]


def write_container(path: pathlib.Path, magic: bytes, header: dict, tensors: list[tuple[str, np.ndarray]]) -> None:
    listed, blobs, offset = [], [], 0
    for name, value in tensors:
        blob = np.ascontiguousarray(value, dtype="<f4").tobytes()
        listed.append({"name": name, "shape": list(value.shape), "offset": offset})
        blob += bytes(-len(blob) % ALIGN)
        blobs.append(blob)
        offset += len(blob)
    text = json.dumps(header | {"tensors": listed}).encode()
    front = magic + struct.pack("<I", len(text)) + text
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(front + bytes(-len(front) % ALIGN) + b"".join(blobs))


def read_container(path: pathlib.Path, magic: bytes) -> tuple[dict, dict[str, np.ndarray]]:
    raw = path.read_bytes()
    if raw[:4] != magic:
        raise ValueError(f"{path} does not start with {magic.decode()}")
    length = struct.unpack_from("<I", raw, 4)[0]
    header = json.loads(raw[8:8 + length])
    base = (8 + length + ALIGN - 1) // ALIGN * ALIGN
    return header, {t["name"]: np.frombuffer(raw, "<f4", int(np.prod(t["shape"])), base + t["offset"]).reshape(t["shape"])
                    for t in header["tensors"]}


def tensors_of(model: MLPLOB) -> list[tuple[str, np.ndarray]]:
    """Every weight under the name that ARCHITECTURE.md uses, in the order the runner needs them."""
    state = {k: v.detach().numpy() for k, v in model.state_dict().items()}
    # Training may push these two below zero, and the network then counts them as zero. Store what it uses.
    for k in ("bin.time_weight", "bin.feature_weight"):
        state[k] = np.maximum(state[k], 0).reshape(1)
    order = ["bin.time_scale", "bin.time_shift", "bin.feature_scale", "bin.feature_shift", "bin.time_weight",
             "bin.feature_weight", "embed.weight", "embed.bias"]
    for b in range(model.config["blocks"]):
        for mix in ("feature_mix", "time_mix"):
            order += [f"{mix}.{b}.{part}.{kind}" for part in ("widen", "narrow", "norm") for kind in ("weight", "bias")]
    order += [f"head.{i}.{kind}" for i in range(len(model.head)) for kind in ("weight", "bias")]
    if set(order) != set(state):
        raise ValueError(f"unexpected weights: {set(order) ^ set(state)}")
    return [(k, state[k]) for k in order]


def write_model(path: pathlib.Path, model: MLPLOB, features: list[str], mean: np.ndarray, std: np.ndarray,
                trained_on: str) -> None:
    header = {"arch": "mlplob", "version": 1, "config": model.config, "features": features,
              "normalize": {"mean": [float(v) for v in np.float32(mean)], "std": [float(v) for v in np.float32(std)]},
              "trained_on": trained_on, "labels": LABELS}
    write_container(path, b"QBM1", header, tensors_of(model))


def read_model(path: pathlib.Path) -> tuple[MLPLOB, dict]:
    header, tensors = read_container(path, b"QBM1")
    model = MLPLOB(**header["config"])
    model.load_state_dict({k: torch.from_numpy(v.copy()).reshape(model.state_dict()[k].shape) for k, v in tensors.items()})
    return model.eval(), header


def normalise(rows: np.ndarray, header: dict) -> np.ndarray:
    n = header["normalize"]
    return (np.float32(rows) - np.float32(n["mean"])) / np.float32(n["std"])


@torch.no_grad()
def predict(model: MLPLOB, rows: np.ndarray, starts: np.ndarray, group: int = 1) -> np.ndarray:
    """Raw scores for windows of already normalised rows, `group` windows at a time."""
    at = np.asarray(starts)[:, None] + np.arange(model.config["window"])
    x = torch.from_numpy(np.float32(rows))
    return torch.cat([model(x[torch.from_numpy(part)]) for part in np.array_split(at, range(group, len(at), group))]).numpy()


def write_vectors(path: pathlib.Path, model_path: pathlib.Path, rows: np.ndarray, starts: np.ndarray, source: str) -> None:
    """`rows` are raw, before normalising, so the runner's own normalising is tested too.

    The answers are computed one window at a time, as the runner works. For the first
    window the file also has the values in between, to find the first step that differs.
    """
    model, header = read_model(model_path)
    x = normalise(rows, header)
    logits = predict(model, x, starts)
    shifted = logits.astype(np.float64) - logits.max(axis=1, keepdims=True)
    probs = np.exp(shifted) / np.exp(shifted).sum(axis=1, keepdims=True)
    with torch.no_grad():
        first = torch.from_numpy(x[starts[0]:starts[0] + model.config["window"]])[None]
        steps = [("step.bin", model.bin(first))]
        steps.append(("step.embed", model.gelu(model.embed(steps[-1][1]))))
        steps.append(("step.block_0", model.time_mix[0](model.feature_mix[0](steps[-1][1]).transpose(1, 2)).transpose(1, 2)))
    write_container(path, b"QBV1", {"model": model_path.name, "source": source, "starts": [int(s) for s in starts]},
                    [("rows", np.float32(rows)), ("logits", logits), ("probs", probs.astype(np.float32))]
                    + [(k, v[0].numpy()) for k, v in steps])


def spread_windows(rows: int, window: int, count: int, strips: int = 4) -> tuple[np.ndarray, np.ndarray]:
    """Picks `count` windows in `strips` runs of neighbours, evenly over a table.

    Returns the rows to keep, and each window's first row within the kept rows.
    """
    each = count // strips
    begin = np.linspace(0, rows - window - each, strips).astype(int)
    length = window + each - 1
    keep = np.concatenate([np.arange(b, b + length) for b in begin])
    return keep, np.concatenate([np.arange(each) + i * length for i in range(strips)])


def fi2010(run: pathlib.Path, data: pathlib.Path, out: pathlib.Path) -> None:
    from . import fi2010 as fi

    saved = torch.load(run / "best.pt", weights_only=True)
    model = MLPLOB(**saved["config"])
    model.load_state_dict(saved["weights"])
    horizon = run.name.split("-h")[1]
    names = [f"{kind}_{m}" for m in range(1, 11) for kind in ("ask_price", "ask_size", "bid_price", "bid_size")]
    names += [f"handcrafted_{i}" for i in range(41, fi.FEATURES + 1)]
    write_model(out / "fi2010.qbm", model, names, np.zeros(fi.FEATURES), np.ones(fi.FEATURES),
                f"FI-2010 (Ntakaris et al. 2017, CC BY 4.0), days 1 to 7, z-scored, horizon {horizon}")
    rows = fi.load(data)["test"][0]
    keep, starts = spread_windows(len(rows), model.config["window"], 32)
    write_vectors(out / "fi2010.qbv", out / "fi2010.qbm", rows[keep], starts,
                  "FI-2010 test days, a small excerpt (Ntakaris et al. 2017, CC BY 4.0)")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--run", type=pathlib.Path, default="/data/models/fi2010/mlplob-small-h10")
    p.add_argument("--data", type=pathlib.Path, default="/data/fi2010")
    p.add_argument("--out", type=pathlib.Path, default="engine/models")
    a = p.parse_args()
    fi2010(a.run, a.data, a.out)


if __name__ == "__main__":
    main()
