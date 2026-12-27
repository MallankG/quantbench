"""DeepLOB, the convolution and LSTM network of Zhang, Zohren and Roberts (2019), IEEE TSP 67(11).

Written from the paper. Two details that the paper leaves open (batch normalisation after
every convolution, tanh in the second block) follow the MIT-licensed re-implementation in
https://github.com/LeonardoBerti00/TLOB. Unlike that code, this returns scores without a
softmax, because the loss applies one itself. Applying it twice flattens the gradient.
"""
import torch
from torch import nn


def _conv(channels_in: int, channels_out: int, kernel, act: nn.Module, **kw) -> list[nn.Module]:
    return [nn.Conv2d(channels_in, channels_out, kernel, **kw), act, nn.BatchNorm2d(channels_out)]


class DeepLOB(nn.Module):
    def __init__(self, window: int = 100, features: int = 40, channels: int = 32, branch: int = 64, memory: int = 64):
        super().__init__()
        if features != 40:
            raise ValueError("DeepLOB reads 10 levels of (ask price, ask size, bid price, bid size)")
        self.config = {"window": window, "features": features}
        leaky, c = nn.LeakyReLU(0.01), channels
        self.levels = nn.Sequential(
            *_conv(1, c, (1, 2), leaky, stride=(1, 2)),    # price with its size
            *_conv(c, c, (4, 1), leaky), *_conv(c, c, (4, 1), leaky),
            *_conv(c, c, (1, 2), nn.Tanh(), stride=(1, 2)),  # ask with bid
            *_conv(c, c, (4, 1), nn.Tanh()), *_conv(c, c, (4, 1), nn.Tanh()),
            *_conv(c, c, (1, 10), leaky),                   # all ten levels
            *_conv(c, c, (4, 1), leaky), *_conv(c, c, (4, 1), leaky))
        self.short = nn.Sequential(*_conv(c, branch, 1, leaky), *_conv(branch, branch, (3, 1), leaky, padding=(1, 0)))
        self.long = nn.Sequential(*_conv(c, branch, 1, leaky), *_conv(branch, branch, (5, 1), leaky, padding=(2, 0)))
        self.pool = nn.Sequential(nn.MaxPool2d((3, 1), 1, (1, 0)), *_conv(c, branch, 1, leaky))
        self.lstm = nn.LSTM(3 * branch, memory, batch_first=True)
        self.out = nn.Linear(memory, 3)
        self.to(memory_format=torch.channels_last)  # same numbers in another order; a third faster on a CPU

    def forward(self, x: torch.Tensor) -> torch.Tensor:  # (batch, window, 40) -> 3 scores
        x = self.levels(x[:, None].contiguous(memory_format=torch.channels_last))
        x = torch.cat((self.short(x), self.long(x), self.pool(x)), dim=1)  # (batch, 3 * branch, time, 1)
        x, _ = self.lstm(x[..., 0].transpose(1, 2))
        return self.out(x[:, -1])
