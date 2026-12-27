"""Which days the assistant may use. The final days stay closed, whatever is asked."""
from __future__ import annotations

import re
from dataclasses import dataclass

# Fixed here, in code, so that no settings file can open them: the two real days
# kept for the one final test.
ALWAYS_FINAL = frozenset({"2025-12-17", "2025-12-18"})


class Refused(Exception):
    """The request breaks a rule. `code` is for programs, the text for people."""

    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code


@dataclass(frozen=True)
class Days:
    explore: tuple[str, ...]  # look around here, as often as you like
    check: tuple[str, ...]    # later days: does it still hold?
    final: tuple[str, ...]    # nobody looks before the one last test

    def __post_init__(self):
        every = [*self.explore, *self.check, *self.final]
        # A day becomes a file name. "./2025-12-17" would open a final day under another name.
        if bad := [d for d in every if not re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}", d)]:
            raise ValueError(f"days must be written YYYY-MM-DD, not {bad}")
        if len(set(every)) != len(every):
            raise ValueError("a day is in two groups")
        if bad := ALWAYS_FINAL & {*self.explore, *self.check}:
            raise ValueError(f"{sorted(bad)} are final days and cannot be used")
        if not self.explore or not self.check:
            raise ValueError("both explore and check need days")
        if max(self.explore) >= min(self.check) or (self.final and max(self.check) >= min(self.final)):
            raise ValueError("explore days must come before check days, and check days before final days")

    def of(self, group: object) -> tuple[str, ...]:
        """The days of a group. Everything else is refused, final days with their own reason."""
        if group == "explore":
            return self.explore
        if group == "check":
            return self.check
        text = str(group)
        if group == "final" or any(d in text for d in ALWAYS_FINAL | set(self.final)):
            raise Refused("final_days", "The final test days are closed to research. "
                                        "Use days = 'explore' or 'check'.")
        raise Refused("unknown_days", f"days must be 'explore' or 'check', not {text[:60]!r}.")

    def guard(self, day: str) -> None:
        """The last lock, called right before anything is opened."""
        if day in ALWAYS_FINAL or day in self.final or day not in {*self.explore, *self.check}:
            raise Refused("final_days", f"{day} is closed to research.")
