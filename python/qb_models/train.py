"""One training loop for every network, made for a slow shared CPU.

The data stays one long table of rows. A window is only its first row number, so
windows that overlap cost no extra memory. Training goes in rounds of `round_windows`
random windows. After each round the network is scored on the validation rows and a
checkpoint is written, so a run that was stopped goes on from its last round.
"""
import dataclasses
import json
import pathlib
import time

import numpy as np
import torch
from torch.nn.functional import cross_entropy

from .scoring import confusion, macro_f1


@dataclasses.dataclass
class Settings:
    lr: float = 3e-4
    batch: int = 32
    round_windows: int = 65_536
    max_rounds: int = 16
    patience: int = 4       # stop after this many rounds without a better validation loss
    halve_after: int = 1    # halve the learning rate after this many such rounds in a row
    ema: float = 0.999      # score a slow moving average of the weights, not the last step
    seed: int = 1
    short_numbers: bool = True  # train with 16-bit numbers (bfloat16), which this CPU multiplies much faster
    val_stride: int = 4     # validation looks at every fourth window; the test looks at all


@dataclasses.dataclass
class Windows:
    """Rows, and for each window its first row and its label."""
    rows: torch.Tensor    # (rows, features), float32
    starts: torch.Tensor  # (windows,), int64
    labels: torch.Tensor  # (windows,), int64
    size: int             # rows in one window

    def __len__(self) -> int:
        return len(self.starts)

    def batch(self, which: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        return self.rows[self.starts[which, None] + torch.arange(self.size)], self.labels[which]

    def every(self, step: int) -> "Windows":
        return Windows(self.rows, self.starts[::step], self.labels[::step], self.size)


@torch.no_grad()
def scores(model: torch.nn.Module, data: Windows, batch: int = 256, short_numbers: bool = False) -> np.ndarray:
    """The three raw outputs for every window. Final scores always use 32-bit numbers."""
    model.eval()
    out = []
    for which in torch.arange(len(data)).split(batch):
        with torch.autocast("cpu", torch.bfloat16, enabled=short_numbers):
            out.append(model(data.batch(which)[0]).float())
    return torch.cat(out).numpy()


def _validate(model, data, short_numbers: bool) -> tuple[float, float]:
    logits = torch.from_numpy(scores(model, data, short_numbers=short_numbers))
    loss = cross_entropy(logits, data.labels).item()
    return loss, float(macro_f1(confusion(data.labels.numpy(), logits.argmax(1).numpy())))


def fit(model: torch.nn.Module, train: Windows, val: Windows, cfg: Settings, folder: pathlib.Path) -> dict:
    """Trains `model` and leaves the best weights in it. Returns the log of all rounds."""
    folder.mkdir(parents=True, exist_ok=True)
    checkpoint = folder / "checkpoint.pt"
    torch.manual_seed(cfg.seed)
    val = val.every(cfg.val_stride)
    opt = torch.optim.Adam(model.parameters(), lr=cfg.lr, fused=True)
    average = torch.optim.swa_utils.AveragedModel(
        model, multi_avg_fn=torch.optim.swa_utils.get_ema_multi_avg_fn(cfg.ema), use_buffers=True)
    state = {"log": [], "best": float("inf"), "stale": 0, "weights": None}
    if checkpoint.exists():
        saved = torch.load(checkpoint, weights_only=True)
        # How long to go on may change between two starts. Everything else changes the result.
        if Settings(**saved["cfg"]) != dataclasses.replace(cfg, max_rounds=saved["cfg"]["max_rounds"],
                                                           patience=saved["cfg"]["patience"]):
            raise SystemExit(f"{checkpoint} was made with other settings; remove it to start again")
        model.load_state_dict(saved["model"]), average.load_state_dict(saved["average"])
        opt.load_state_dict(saved["opt"])
        state = saved["state"]
    while len(state["log"]) < cfg.max_rounds and state["stale"] < cfg.patience:
        began, number = time.time(), len(state["log"])
        order = np.random.default_rng([cfg.seed, number]).permutation(len(train))[:cfg.round_windows]
        model.train()
        total = 0.0
        for which in torch.from_numpy(order).split(cfg.batch):
            x, y = train.batch(which)
            with torch.autocast("cpu", torch.bfloat16, enabled=cfg.short_numbers):
                out = model(x)
            loss = cross_entropy(out.float(), y)
            opt.zero_grad()
            loss.backward()
            opt.step()
            average.update_parameters(model)
            total += loss.item() * len(which)
        val_loss, val_f1 = _validate(average.module, val, cfg.short_numbers)
        if val_loss < state["best"]:
            state |= {"best": val_loss, "stale": 0,
                      "weights": {k: v.clone() for k, v in average.module.state_dict().items()}}
        else:
            state["stale"] += 1
            if state["stale"] % cfg.halve_after == 0:
                for group in opt.param_groups:
                    group["lr"] /= 2
        entry = {"round": number + 1, "windows": len(order), "train_loss": total / len(order),
                 "val_loss": val_loss, "val_f1": val_f1, "lr": opt.param_groups[0]["lr"],
                 "seconds": round(time.time() - began, 1)}
        state["log"].append(entry)
        print(json.dumps(entry), flush=True)
        partial = checkpoint.with_suffix(".tmp")
        torch.save({"cfg": dataclasses.asdict(cfg), "model": model.state_dict(), "average": average.state_dict(),
                    "opt": opt.state_dict(), "state": state}, partial)
        partial.replace(checkpoint)
    model.load_state_dict(state["weights"])
    return {"settings": dataclasses.asdict(cfg), "best_val_loss": state["best"], "rounds": state["log"]}
