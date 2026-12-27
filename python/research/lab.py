"""The rules around the backtester: approved settings, allowed days, every try on the log."""
from __future__ import annotations

import contextlib
import fcntl
import functools
import json
import math
import os
import pathlib
import subprocess
from dataclasses import dataclass, field
from typing import Protocol

from research import stats
from research.days import Days, Refused
from research.trial_log import TrialLog

VERDICTS = ("helps", "does_not_help", "unclear")
MAX_TEXT = 6_000


@dataclass(frozen=True)
class DayResult:
    """One strategy on one day."""
    profit: list[float]  # dollars after costs, one number per minute
    fills: int
    before_costs: float  # dollars, whole day


class Backtester(Protocol):
    version: str

    def run(self, day: str, settings: dict[str, float]) -> DayResult: ...


@dataclass(frozen=True)
class Setting:
    low: float
    high: float
    default: float
    unit: str
    meaning: str
    whole: bool = False  # only whole numbers

    def check(self, name: str, value: object) -> float:
        if isinstance(value, int) and abs(value) > 10**15:  # may be too large for a float, or to print
            raise Refused("bad_value", f"{name} is far too large.")
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
            raise Refused("bad_value", f"{name} must be a number.")
        if not self.low <= value <= self.high:
            raise Refused("out_of_range", f"{name} must be from {self.low:g} to {self.high:g}, not {value:g}.")
        if self.whole and value != int(value):
            raise Refused("bad_value", f"{name} must be a whole number.")
        return int(value) if self.whole else float(value)


@dataclass(frozen=True)
class Market:
    """One research question: a set of days, a strategy and an idea to test."""
    name: str
    idea: str
    days: Days
    settings: dict[str, Setting]
    data_version: str
    max_runs: int = 40
    engine: dict = field(default_factory=dict)  # what the backtester needs: folder, stock, strategy

    @staticmethod
    def load(path: str | os.PathLike) -> Market:
        d = json.loads(pathlib.Path(path).read_text())
        return Market(
            name=d["name"], idea=d["idea"], data_version=d["data_version"],
            days=Days(**{k: tuple(v) for k, v in d["days"].items()}),
            settings={k: Setting(**v) for k, v in d["settings"].items()},
            max_runs=d.get("max_runs", 40), engine=d.get("engine", {}))

    def defaults(self) -> dict[str, float]:
        return {k: s.default for k, s in self.settings.items()}


def code_version() -> str:
    """The commit of this code, with a mark when files were changed since."""
    git = ["git", "-C", str(pathlib.Path(__file__).parent)]
    try:
        commit = subprocess.run([*git, "rev-parse", "--short=12", "HEAD"],
                                capture_output=True, text=True, check=True).stdout.strip()
        changed = subprocess.run([*git, "status", "--porcelain", "--untracked-files=no"],
                                 capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return os.environ.get("QB_COMMIT", "unknown")
    return commit + ("+changes" if changed else "")


def one_at_a_time(tool):
    """Makes requests wait for each other, also across servers that share the folder. Otherwise
    ten calls at once would all see a log with room for one more run, and none of the others."""
    @functools.wraps(tool)
    def wait_and_run(self, *args):
        self.folder.mkdir(parents=True, exist_ok=True)
        with contextlib.closing(open(self.folder / "lab.lock", "w")) as f:
            fcntl.flock(f, fcntl.LOCK_EX)  # let go when the file closes
            return tool(self, *args)
    return wait_and_run


class Lab:
    def __init__(self, market: Market, backtester: Backtester, folder: str | os.PathLike):
        self.market, self.backtester = market, backtester
        self.folder = pathlib.Path(folder)
        self.log = TrialLog(self.folder / "trials.jsonl")
        self.versions = {"data": market.data_version, "code": code_version(),
                         "engine": backtester.version}
        self._cache: dict[tuple, DayResult] = {}

    # --- the four things an assistant can do ---

    def list_settings(self) -> dict:
        m = self.market
        return {
            "market": m.name,
            "idea_to_test": m.idea,
            "settings": {k: {"from": s.low, "to": s.high, "default": s.default, "unit": s.unit,
                             "whole_numbers_only": s.whole, "meaning": s.meaning}
                         for k, s in m.settings.items()},
            "fixed": m.engine.get("fixed", {}),
            "days": {
                "explore": {"dates": list(m.days.explore), "use": "Look around. The default."},
                "check": {"dates": list(m.days.check),
                          "use": "Later days. See if what you found still holds. Each new setting "
                                 "tried here counts against you, so try few."},
                "final": "Closed. Asking for them is refused and logged.",
            },
            "max_runs": m.max_runs,
            "how_results_read": "improvement = profit after costs per minute, minus that of the default "
                                "settings in the same minute. chance_above_zero_after_tries is the "
                                "deflated Sharpe ratio: it goes down as you try more settings.",
        }

    @one_at_a_time
    def run_backtest(self, settings: object, hypothesis: object) -> dict:
        """Runs one try. Whatever happens, one line is added to the log."""
        asked = {"settings": _loggable(settings), "hypothesis": _loggable(hypothesis)}
        try:
            group, values = self._check(settings, hypothesis)
            days = self.market.days.of(group)
        except Refused as e:
            self._add("refused", **asked, error={"code": e.code, "message": str(e)})
            return {"error": {"code": e.code, "message": str(e)}}
        try:
            results = {day: (self._day(day, values), self._day(day, self.market.defaults()))
                       for day in days}
            result = self._score(group, values, results)
        except Exception as e:  # a crash is a try as well, so it goes on the log
            text = f"{type(e).__name__}: {e}"[:500]
            self._add("failed", **asked, days=group, error={"code": "failed", "message": text})
            return {"error": {"code": "failed", "message": text}}
        entry = self._add("backtest", settings=values, days=group, hypothesis=hypothesis, result=result)
        return {"try": entry["n"], "days": group, "settings": values, **result}

    def read_log(self) -> dict:
        entries, head = self.log.read()
        hidden = {"previous", "versions"}
        return {"entries": [{k: v for k, v in e.items() if k not in hidden} for e in entries],
                "count": _counts(entries), "head": head}

    @one_at_a_time
    def write_report(self, verdict: object, text: object) -> dict:
        """The end of the study. The counts are added by this program, not by the writer."""
        entries, _ = self.log.read()
        error = None
        if verdict not in VERDICTS:
            error = ("bad_verdict", f"verdict must be one of {', '.join(VERDICTS)}.")
        elif not isinstance(text, str) or not text.strip() or len(text) > MAX_TEXT:
            error = ("bad_text", f"text must hold 1 to {MAX_TEXT} characters.")
        elif _closed(entries):
            error = ("closed", "This study already has its report.")
        elif not any(e["kind"] == "backtest" for e in entries):
            error = ("no_tries", "Run at least one backtest before you conclude.")
        if error:
            self._add("refused", verdict=_loggable(verdict), error={"code": error[0], "message": error[1]})
            return {"error": {"code": error[0], "message": error[1]}}
        facts = {"tries": _counts(entries), "check_days": _on_check(entries)}
        entry = self._add("report", verdict=verdict, text=text, facts=facts)
        _, head = self.log.read()
        path = self.folder / "report.md"
        path.write_text(_page(self.market, verdict, text, facts, self.versions, entry, head),
                        encoding="utf-8", errors="replace")
        return {"saved": path.name, "verdict": verdict, **facts, "head": head}

    # --- behind the scenes ---

    def _add(self, kind: str, **fields) -> dict:
        return self.log.append(kind, market=self.market.name, versions=self.versions, **fields)

    def _check(self, settings: object, hypothesis: object) -> tuple[object, dict[str, float]]:
        entries, _ = self.log.read()
        if _closed(entries):
            raise Refused("closed", "This study already has its report. No more tries.")
        if sum(e["kind"] == "backtest" for e in entries) >= self.market.max_runs:
            raise Refused("too_many_runs", f"All {self.market.max_runs} runs are used. Write the report.")
        if not isinstance(hypothesis, str) or not hypothesis.strip() or len(hypothesis) > 1_000:
            raise Refused("no_hypothesis", "Say in 1 to 1,000 characters what you expect and why.")
        if not isinstance(settings, dict):
            raise Refused("bad_settings", "settings must be an object, for example {\"days\": \"explore\"}.")
        chosen = dict(settings)
        group = chosen.pop("days", "explore")
        if unknown := sorted(set(map(str, chosen)) - set(self.market.settings)):
            raise Refused("unknown_setting", f"Not on the approved list: {', '.join(unknown)[:200]}. "
                                             f"Choices: days, {', '.join(self.market.settings)}.")
        values = self.market.defaults()
        for name, value in chosen.items():
            values[name] = self.market.settings[name].check(name, value)
        return group, values

    def _day(self, day: str, values: dict[str, float]) -> DayResult:
        self.market.days.guard(day)
        key = (day, *sorted(values.items()))
        if key not in self._cache:
            self._cache[key] = self.backtester.run(day, values)
        return self._cache[key]

    def _score(self, group: object, values: dict, results: dict) -> dict:
        own, gain, by_day = [], [], []
        for day, (mine, base) in results.items():
            if len(mine.profit) != len(base.profit):
                raise ValueError(f"{day}: the two runs cover different minutes")
            diff = [a - b for a, b in zip(mine.profit, base.profit)]
            own += mine.profit
            gain += diff
            by_day.append({"day": day, "profit_after_costs": round(sum(mine.profit), 2),
                           "profit_before_costs": round(mine.before_costs, 2), "fills": mine.fills,
                           "improvement": round(sum(diff), 2)})
        others = [] if values == self.market.defaults() else self._others(group, values)
        # The number of tries only means something for the improvement, which is what we search on.
        profit = {k: v for k, v in stats.summarize(own).items()
                  if k in ("intervals", "mean", "sharpe", "chance_above_zero")}
        return {"by_day": by_day, "profit": _rounded(profit),
                "improvement": _rounded(stats.summarize(gain, others))}

    def _others(self, group: object, values: dict) -> list[float]:
        """The Sharpe ratio of the improvement for every other setting tried on these days."""
        seen: dict[tuple, float] = {}
        for e in self.log.read()[0]:
            if (e["kind"] == "backtest" and e["days"] == group
                    and e["settings"] not in (values, self.market.defaults())):
                seen[tuple(sorted(e["settings"].items()))] = e["result"]["improvement"]["sharpe"]
        return list(seen.values())


def _loggable(value: object) -> object:
    """What was asked, short enough to log, whatever it was."""
    try:
        text = json.dumps(value, allow_nan=False)
    except (TypeError, ValueError, RecursionError):
        try:
            return repr(value)[:1_000]
        except (ValueError, RecursionError):  # a number with thousands of digits, or lists in lists in lists
            return f"a {type(value).__name__} that cannot be printed"
    return value if len(text) <= 2_000 else text[:1_000]


def _rounded(d: dict) -> dict:
    return {k: v if isinstance(v, int) else float(f"{v:.5g}") for k, v in d.items()}


def _closed(entries: list[dict]) -> bool:
    return any(e["kind"] == "report" for e in entries)


def _counts(entries: list[dict]) -> dict:
    return {kind: sum(e["kind"] == kind for e in entries) for kind in ("backtest", "refused", "failed")}


def _on_check(entries: list[dict]) -> list[dict]:
    """Every try on the check days, good or bad, so that a report cannot leave one out."""
    return [{"try": e["n"], "settings": e["settings"], "improvement": e["result"]["improvement"]}
            for e in entries if e["kind"] == "backtest" and e["days"] == "check"]


def _page(m: Market, verdict: str, text: str, facts: dict, versions: dict, entry: dict, head: str) -> str:
    c = facts["tries"]
    lines = [
        f"# Report: {m.name}", "", f"**Verdict: {verdict.replace('_', ' ')}**", "",
        f"Idea: {m.idea}", "",
        # As a quote, so that the writer cannot copy the program's part below.
        *(f"> {line}" for line in text.strip().splitlines()), "",
        "## Added by the program", "",
        f"- Tries: {c['backtest']} backtests, {c['refused']} refused, {c['failed']} failed.",
        f"- Data {versions['data']}, code {versions['code']}, engine {versions['engine']}.",
        f"- Report time {entry['time']}, line {entry['n']} of the log, log fingerprint `{head}`.",
        "- Every try on the check days:", ""]
    if not facts["check_days"]:
        lines.append("  None. The idea was never tested on later days.")
    for t in facts["check_days"]:
        i = t["improvement"]
        settings = ", ".join(f"{k}={v:g}" for k, v in t["settings"].items())
        lines.append(f"  - Line {t['try']} ({settings}): improvement {i['mean']:.4g} dollars a minute, "
                     f"deflated Sharpe score {100 * i['chance_above_zero_after_tries']:.1f}%, "
                     f"{i['tries']} settings tried.")
    lines += ["", "The deflated Sharpe score says how often pure luck, with as many settings tried, would "
                  "look worse than this. It is not the chance that the idea is good."]
    return "\n".join(lines) + "\n"
