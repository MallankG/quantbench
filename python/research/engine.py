"""Runs the C++ backtester, one process for each day and setting."""
from __future__ import annotations

import hashlib
import json
import os
import pathlib
import subprocess

from research.lab import Backtester, DayResult, Market


class ProgramBacktester:
    """Calls qb_backtest on <folder>/<day>.itch and cuts its profit curve into minutes."""

    def __init__(self, program: str | os.PathLike, folder: str | os.PathLike, engine: dict,
                 seconds: float = 300):
        self.program, self.folder = pathlib.Path(program).resolve(), pathlib.Path(folder)
        self.engine, self.seconds = engine, seconds
        self.version = hashlib.sha256(self.program.read_bytes()).hexdigest()[:12]

    def run(self, day: str, settings: dict[str, float]) -> DayResult:
        request = {"strategy": self.engine["strategy"], "from": self.engine["from"],
                   "to": self.engine["to"], "params": settings, **self.engine["fixed"]}
        done = subprocess.run(
            [self.program, f"--symbol={self.engine['symbol']}", f"--request={json.dumps(request)}",
             str(self.folder / f"{day}.itch")],
            capture_output=True, text=True, timeout=self.seconds)
        if done.returncode != 0:
            raise RuntimeError(f"qb_backtest: {done.stderr.strip()[:300]}")
        out = json.loads(done.stdout)
        return DayResult(profit=per_minute(out["curve"], self.engine["from"], self.engine["to"]),
                         fills=out["summary"]["fills"], before_costs=out["summary"]["pnl_before"])


def _seconds(clock: str) -> int:
    parts = [int(float(p)) for p in clock.split(":")] + [0]
    return parts[0] * 3600 + parts[1] * 60 + parts[2]


def per_minute(curve: list[dict], start: str, end: str) -> list[float]:
    """Profit after costs in each minute. The last minute also gets the cost of closing the
    position, which happens right after the end. Every setting gives the same number of
    minutes, so that two runs can be compared minute by minute."""
    first, last = _seconds(start), _seconds(end)
    at = [0.0] * ((last - first) // 60 + 1)  # profit so far, at the start of each minute
    point = 0
    for i in range(len(at)):
        while point < len(curve) and _seconds(curve[point]["t"]) <= first + 60 * i:
            at[i] = curve[point]["after"]
            point += 1
        if i > 0 and point == 0:
            raise ValueError("the profit curve starts too late")
        if i + 1 < len(at):
            at[i + 1] = at[i]
    at[-1] = curve[-1]["after"]
    return [b - a for a, b in zip(at, at[1:])]


def open_backtester(market: Market) -> Backtester:
    return ProgramBacktester(market.engine["program"], market.engine["folder"], market.engine)
