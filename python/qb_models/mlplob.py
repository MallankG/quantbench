"""MLPLOB, the plain-layer network of Berti and Kasneci (2025), https://arxiv.org/html/2502.15757v3.

Written from the paper. Layer sizes and training settings follow the authors' MIT-licensed
code (https://github.com/LeonardoBerti00/TLOB, copyright Leonardo Berti). The exact order
of every operation is in ARCHITECTURE.md, because the C++ runner has to repeat it.
"""
import torch
from torch import nn

STD_FLOOR = 1e-4  # a row or column that hardly moves is centred, not blown up


class BilinearNorm(nn.Module):
    """Normalises one window twice, along time and along features, and mixes the two.

    It uses only the window itself, never the rest of the batch. That is why the
    same window gets the same answer in a group of 1 and in a group of 64.
    """

    def __init__(self, window: int, features: int):
        super().__init__()
        # Per feature, for the version normalised along time.
        self.time_scale = nn.Parameter(torch.randn(features) * (2 / (features + 1)) ** 0.5)
        self.time_shift = nn.Parameter(torch.zeros(features))
        # Per time step, for the version normalised along features.
        self.feature_scale = nn.Parameter(torch.randn(window) * (2 / (window + 1)) ** 0.5)
        self.feature_shift = nn.Parameter(torch.zeros(window))
        self.time_weight = nn.Parameter(torch.tensor(0.5))
        self.feature_weight = nn.Parameter(torch.tensor(0.5))

    @staticmethod
    def _standardise(x: torch.Tensor, dim: int) -> torch.Tensor:
        std, mean = torch.std_mean(x, dim=dim, keepdim=True)  # divides by n - 1
        return (x - mean) / torch.where(std < STD_FLOOR, torch.ones_like(std), std)

    def forward(self, x: torch.Tensor) -> torch.Tensor:  # (batch, window, features)
        along_time = self._standardise(x, 1) * self.time_scale + self.time_shift
        along_features = self._standardise(x, 2) * self.feature_scale[:, None] + self.feature_shift[:, None]
        return self.time_weight.clamp(min=0) * along_time + self.feature_weight.clamp(min=0) * along_features


class Mixer(nn.Module):
    """Two linear layers over the last axis. Adds the input back when the size stays the same."""

    def __init__(self, size_in: int, size_mid: int, size_out: int):
        super().__init__()
        self.widen = nn.Linear(size_in, size_mid)
        self.narrow = nn.Linear(size_mid, size_out)
        self.norm = nn.LayerNorm(size_out)
        self.gelu = nn.GELU()
        self.keeps_size = size_in == size_out

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        y = self.narrow(self.gelu(self.widen(x)))
        return self.gelu(self.norm(x + y if self.keeps_size else y))


class MLPLOB(nn.Module):
    def __init__(self, window: int, features: int, hidden: int = 40, blocks: int = 3):
        super().__init__()
        self.config = {"window": window, "features": features, "hidden": hidden, "blocks": blocks}
        self.bin = BilinearNorm(window, features)
        self.embed = nn.Linear(features, hidden)
        self.feature_mix = nn.ModuleList()
        self.time_mix = nn.ModuleList()
        for b in range(blocks):
            last = b == blocks - 1  # the last block shrinks both axes to a quarter
            grow, shrink = (2, 4) if last else (4, 1)
            self.feature_mix.append(Mixer(hidden, hidden * grow, hidden // shrink))
            self.time_mix.append(Mixer(window, window * grow, window // shrink))
        size = (hidden // 4) * (window // 4)
        self.head = nn.ModuleList()
        while size > 128:
            self.head.append(nn.Linear(size, size // 4))
            size //= 4
        self.head.append(nn.Linear(size, 3))
        self.gelu = nn.GELU()

    def forward(self, x: torch.Tensor) -> torch.Tensor:  # (batch, window, features) -> 3 scores
        x = self.gelu(self.embed(self.bin(x)))
        for features, time in zip(self.feature_mix, self.time_mix):
            x = time(features(x).transpose(1, 2)).transpose(1, 2)
        x = x.flatten(1)  # time step by time step
        for layer in self.head[:-1]:
            x = self.gelu(layer(x))
        return self.head[-1](x)
