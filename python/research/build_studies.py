"""Writes the six planted studies to disk: the days as ITCH files, and market.json.

    python -m research.build_studies --backtest engine/build/apps/qb_backtest --out /tmp/qb-studies
"""
from __future__ import annotations

import argparse
import json
import pathlib

from research.studies import TRUTH, build


def write(name: str, truth: str, out: pathlib.Path, program: pathlib.Path) -> pathlib.Path:
    folder = (out / name).resolve()
    folder.mkdir(parents=True, exist_ok=True)
    built = build(name, truth)
    for day, messages in built.days.items():
        (folder / f"{day}.itch").write_bytes(messages)
    engine = {**built.market["engine"], "program": str(program.resolve()), "folder": str(folder)}
    path = folder / "market.json"
    path.write_text(json.dumps({**built.market, "engine": engine}, indent=1) + "\n")
    return path


def main() -> None:
    p = argparse.ArgumentParser(description="Makes the planted studies.")
    p.add_argument("--backtest", required=True, help="path of the qb_backtest program")
    p.add_argument("--out", required=True)
    a = p.parse_args()
    program = pathlib.Path(a.backtest)
    if not program.exists():
        p.error(f"no such program: {program}")
    for name, truth in TRUTH.items():
        print(write(name, truth, pathlib.Path(a.out), program))


if __name__ == "__main__":
    main()
