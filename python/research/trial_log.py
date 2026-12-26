"""A log that can only grow. Each line holds the fingerprint of the line before it.

Change, remove or swap any line, and every fingerprint after it stops matching.
The chain alone cannot show that lines were cut off at the END. For that, note
the "head" (the fingerprint of the last line) somewhere else: every report holds
it, and `verify` can be given one to look for.

    python -m research.trial_log verify trials.jsonl [--head FINGERPRINT]
"""
from __future__ import annotations

import argparse
import datetime
import fcntl
import hashlib
import json
import os
import pathlib
import sys

START = "0" * 64  # what the first line points at


class BrokenLog(Exception):
    """The log was edited."""


def fingerprint(line: bytes) -> str:
    return hashlib.sha256(line).hexdigest()


class TrialLog:
    def __init__(self, path: str | os.PathLike):
        self.path = pathlib.Path(path)

    def append(self, kind: str, **fields) -> dict:
        """Adds one line and returns it. Refuses to build on a log that was edited."""
        self.path.parent.mkdir(parents=True, exist_ok=True)
        # O_APPEND: the system itself puts every write at the end.
        fd = os.open(self.path, os.O_RDWR | os.O_APPEND | os.O_CREAT, 0o644)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX)  # two servers may share one log
            entries, head = self._check(self.path.read_bytes())
            entry = {
                "n": len(entries) + 1,
                "time": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
                "kind": kind,
                **fields,
                "previous": head,
            }
            line = json.dumps(entry, sort_keys=True, allow_nan=False).encode() + b"\n"
            view = memoryview(line)
            while view:
                view = view[os.write(fd, view):]
            os.fsync(fd)
            return entry
        finally:
            os.close(fd)  # this also lets go of the lock

    def read(self) -> tuple[list[dict], str]:
        """All lines and the head. Raises BrokenLog when a fingerprint does not match."""
        return self._check(self.path.read_bytes() if self.path.exists() else b"")

    @staticmethod
    def _check(data: bytes) -> tuple[list[dict], str]:
        if data and not data.endswith(b"\n"):
            raise BrokenLog("the last line is cut off")
        head, entries = START, []
        for n, line in enumerate(data.splitlines(keepends=True), 1):
            try:
                entry = json.loads(line)
            except ValueError:
                raise BrokenLog(f"line {n} is not JSON") from None
            if not isinstance(entry, dict) or entry.get("n") != n or entry.get("previous") != head:
                raise BrokenLog(f"line {n} does not follow the line before it")
            head = fingerprint(line)
            entries.append(entry)
        return entries, head


def heads(path: str | os.PathLike) -> list[str]:
    """The fingerprint after each line: what the head was at every moment."""
    return [fingerprint(line) for line in pathlib.Path(path).read_bytes().splitlines(keepends=True)]


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description="Checks a trial log.")
    p.add_argument("command", choices=["verify"])
    p.add_argument("path")
    p.add_argument("--head", help="a head noted earlier: it must still be in the log")
    a = p.parse_args(argv)
    if not pathlib.Path(a.path).exists():
        print(f"no such file: {a.path}")
        return 1
    try:
        entries, head = TrialLog(a.path).read()
    except BrokenLog as e:
        print(f"BROKEN: {e}")
        return 1
    if a.head and a.head not in heads(a.path):
        print("BROKEN: the noted head is gone, so lines were cut off or rewritten")
        return 1
    print(f"in order: {len(entries)} lines, head {head}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
