"""The networks: against a slow loop version, group sizes, export, and the training loop."""
import json
import math

import numpy as np
import pytest
import torch

from qb_models import export, scoring
from qb_models.deeplob import DeepLOB
from qb_models.mlplob import MLPLOB
from qb_models.train import Settings, Windows, fit, scores


@pytest.fixture(autouse=True)
def seed():
    torch.manual_seed(1)


def slow_mlplob(tensors: dict, cfg: dict, x: np.ndarray) -> np.ndarray:
    """ARCHITECTURE.md, step by step, with plain Python loops and doubles. No PyTorch."""
    gelu = lambda v: 0.5 * v * (1 + math.erf(v / math.sqrt(2)))
    w = {k: v.astype(np.float64) for k, v in tensors.items()}

    def linear(name, v):
        return [sum(a * b for a, b in zip(row, v)) + c for row, c in zip(w[name + ".weight"], w[name + ".bias"])]

    def spread(v):
        mean = sum(v) / len(v)
        sd = math.sqrt(sum((a - mean) ** 2 for a in v) / (len(v) - 1))
        return mean, sd if sd >= 1e-4 else 1.0

    def mixer(name, v):
        y = linear(name + ".narrow", [gelu(a) for a in linear(name + ".widen", v)])
        if len(y) == len(v):
            y = [a + b for a, b in zip(y, v)]
        mean = sum(y) / len(y)
        root = math.sqrt(sum((a - mean) ** 2 for a in y) / len(y) + 1e-5)
        return [gelu((a - mean) / root * s + b) for a, s, b in zip(y, w[name + ".norm.weight"], w[name + ".norm.bias"])]

    rows, columns = x.shape
    time, feature = [spread(x[:, f]) for f in range(columns)], [spread(x[t]) for t in range(rows)]
    z = [[w["bin.time_weight"][0] * ((x[t, f] - time[f][0]) / time[f][1] * w["bin.time_scale"][f] + w["bin.time_shift"][f])
          + w["bin.feature_weight"][0] * ((x[t, f] - feature[t][0]) / feature[t][1] * w["bin.feature_scale"][t]
                                          + w["bin.feature_shift"][t]) for f in range(columns)] for t in range(rows)]
    z = [[gelu(a) for a in linear("embed", row)] for row in z]
    for b in range(cfg["blocks"]):
        z = [mixer(f"feature_mix.{b}", row) for row in z]
        z = [list(r) for r in zip(*[mixer(f"time_mix.{b}", list(column)) for column in zip(*z)])]
    v, layers = [a for row in z for a in row], sum(k.startswith("head.") for k in w) // 2
    for i in range(layers):
        v = linear(f"head.{i}", v)
        if i + 1 < layers:
            v = [gelu(a) for a in v]
    return np.array(v)


@pytest.mark.parametrize("window,features,hidden,blocks", [(8, 5, 4, 1), (12, 7, 8, 2), (64, 6, 40, 3)])
def test_written_steps_give_the_same_answer(tmp_path, window, features, hidden, blocks):
    model = MLPLOB(window, features, hidden, blocks).eval()
    with torch.no_grad():
        model.bin.feature_weight.fill_(-0.3)  # must count as zero, and be stored as zero
    export.write_model(tmp_path / "m.qbm", model, [f"f{i}" for i in range(features)], np.zeros(features),
                       np.ones(features), "nothing")
    header, tensors = export.read_container(tmp_path / "m.qbm", b"QBM1")
    assert tensors["bin.feature_weight"][0] == 0
    x = np.random.default_rng(1).normal(size=(window, features)).astype(np.float32)
    x[:, 2] = 3.0  # a column that never moves
    with torch.no_grad():
        want = model(torch.from_numpy(x)[None])[0].numpy()
    assert slow_mlplob(tensors, header["config"], x) == pytest.approx(want, abs=1e-5)


def test_flat_window_stays_finite():
    assert torch.isfinite(MLPLOB(16, 4, 8, 2)(torch.zeros(2, 16, 4))).all()


def test_layer_sizes_of_the_paper():
    model = MLPLOB(384, 144)
    assert [tuple(layer.weight.shape) for layer in model.head] == [(240, 960), (60, 240), (3, 60)]
    assert model.time_mix[0].widen.weight.shape == (1536, 384)
    assert model.time_mix[2].narrow.weight.shape == (96, 768)


@pytest.mark.parametrize("model,shape", [(MLPLOB(32, 6, 16, 2), (32, 6)), (DeepLOB(), (100, 40))])
def test_group_size_does_not_change_decisions(model, shape):
    model.eval()
    x = torch.randn(64, *shape)
    with torch.no_grad():
        together = model(x)
        alone = torch.cat([model(x[i:i + 1]) for i in range(64)])
    assert (together.argmax(1) == alone.argmax(1)).all()
    assert (together - alone).abs().max() < 1e-4


def test_deeplob_reads_only_its_window_and_knows_its_input():
    model = DeepLOB().eval()
    assert model(torch.randn(3, 100, 40)).shape == (3, 3)
    assert sum(p.numel() for p in model.parameters()) == 143_907
    with pytest.raises(ValueError):
        DeepLOB(features=144)


def test_vectors_and_model_survive_the_trip(tmp_path):
    model = MLPLOB(16, 4, 8, 2).eval()
    mean, std = np.arange(4.0), np.array([1.0, 2, 3, 4])
    export.write_model(tmp_path / "m.qbm", model, list("abcd"), mean, std, "nothing")
    back, header = export.read_model(tmp_path / "m.qbm")
    assert all(torch.equal(a, b) for a, b in zip(model.state_dict().values(), back.state_dict().values()))
    raw = (tmp_path / "m.qbm").read_bytes()
    length = int.from_bytes(raw[4:8], "little")
    assert json.loads(raw[8:8 + length])["labels"] == ["up", "flat", "down"]
    assert all(t["offset"] % 64 == 0 for t in header["tensors"]) and len(raw) % 64 == 0

    rows = np.random.default_rng(1).normal(size=(500, 4)).astype(np.float32)
    keep, starts = export.spread_windows(len(rows), 16, 12)
    assert len(starts) == 12 and starts.max() + 16 <= len(keep)
    export.write_vectors(tmp_path / "m.qbv", tmp_path / "m.qbm", rows[keep], starts, "random numbers")
    head, t = export.read_container(tmp_path / "m.qbv", b"QBV1")
    assert head["starts"] == starts.tolist()
    again = export.predict(back, export.normalise(t["rows"], header), starts, group=5)
    assert again == pytest.approx(t["logits"], abs=1e-5)
    assert t["probs"].sum(axis=1) == pytest.approx(1)
    with pytest.raises(ValueError):
        export.read_container(tmp_path / "m.qbv", b"QBM1")


def test_macro_f1_by_hand():
    truth, guess = np.array([0, 0, 1, 1, 2, 2]), np.array([0, 1, 1, 1, 2, 0])
    # up: 2*1/(2+2)=0.5, flat: 2*2/(3+2)=0.8, down: 2*1/(1+2)=2/3
    assert scoring.macro_f1(scoring.confusion(truth, guess)) == pytest.approx(100 * (0.5 + 0.8 + 2 / 3) / 3)
    sklearn = pytest.importorskip("sklearn.metrics")
    rng = np.random.default_rng(1)
    a, b = rng.integers(0, 3, 1000), rng.integers(0, 3, 1000)
    assert scoring.macro_f1(scoring.confusion(a, b)) == pytest.approx(100 * sklearn.f1_score(a, b, average="macro"))
    assert 0 < scoring.f1_error(a, b, block=50) < 6


def pattern(rows: int, window: int, seed: int) -> Windows:
    """Up when the newest row of feature 0 is high, down when it is low."""
    x = torch.randn(rows, 5, generator=torch.Generator().manual_seed(seed))
    starts = torch.arange(rows - window + 1)
    last = x[window - 1:, 0]
    return Windows(x, starts, torch.where(last > 0.43, 0, torch.where(last < -0.43, 2, 1)), window)


def test_training_learns_and_goes_on_after_a_stop(tmp_path):
    train, val = pattern(6000, 16, 1), pattern(1500, 16, 2)
    cfg = Settings(lr=2e-3, batch=64, round_windows=5000, max_rounds=4, ema=0.9, val_stride=1)
    torch.manual_seed(1)
    whole = MLPLOB(16, 5, 16, 2)
    log = fit(whole, train, val, cfg, tmp_path / "whole")
    assert log["rounds"][-1]["val_f1"] > 85

    # The same run, stopped after two rounds and picked up by a new process.
    torch.manual_seed(1)
    part = MLPLOB(16, 5, 16, 2)
    folder = tmp_path / "part"
    seen = []

    class Stop(Exception):
        pass

    def stop_after_two(text, **_):
        seen.append(text)
        if len(seen) == 2:
            raise Stop

    from qb_models import train as module
    module.print = stop_after_two  # the round is reported just before its checkpoint is written
    try:
        with pytest.raises(Stop):
            fit(part, train, val, cfg, folder)
    finally:
        del module.print
    resumed = MLPLOB(16, 5, 16, 2)
    again = fit(resumed, train, val, cfg, folder)
    assert [r["round"] for r in again["rounds"]] == [1, 2, 3, 4]
    assert again["rounds"][-1]["val_loss"] == pytest.approx(log["rounds"][-1]["val_loss"], abs=0.02)
    assert scores(resumed, val).shape == (len(val), 3)
    with pytest.raises(SystemExit):
        fit(MLPLOB(16, 5, 16, 2), train, val, Settings(lr=1), folder)


def test_batches_are_the_right_rows():
    data = Windows(torch.arange(20.0).reshape(10, 2), torch.tensor([0, 3, 6]), torch.tensor([0, 1, 2]), 4)
    x, y = data.batch(torch.tensor([1]))
    assert x[0, :, 0].tolist() == [6, 8, 10, 12] and y.tolist() == [1]
