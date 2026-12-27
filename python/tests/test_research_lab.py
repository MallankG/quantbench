import json
import time
from concurrent.futures import ThreadPoolExecutor

import pytest
from research_fake import DAYS, FakeBacktester, market_file

from research import baseline
from research.days import ALWAYS_FINAL, Days, Refused
from research.lab import Lab
from research.trial_log import TrialLog, heads, main as log_tool

USABLE = DAYS["explore"] + DAYS["check"]


@pytest.fixture
def lab(tmp_path):
    return Lab(market_file(tmp_path), FakeBacktester(1.0, USABLE), tmp_path / "run")


def kinds(lab):
    return [e["kind"] for e in lab.log.read()[0]]


# --- the final days ---

@pytest.mark.parametrize("days", ["final", "2025-12-17", "2025-12-18", ["2025-12-17"], "2030-01-14",
                                  ["2030-01-07", "2030-01-15"], "all", None, 7, "check "])
def test_final_and_unknown_days_are_refused_before_anything_is_opened(lab, days):
    out = lab.run_backtest({"days": days, "lean": 1}, "a look at the end")
    assert out["error"]["code"] in ("final_days", "unknown_days")
    assert lab.backtester.opened == []
    assert kinds(lab) == ["refused"]
    if days not in ("all", None, 7, "check "):
        assert out["error"]["code"] == "final_days"


def test_the_real_final_days_cannot_be_opened_by_a_settings_file(tmp_path):
    assert ALWAYS_FINAL == {"2025-12-17", "2025-12-18"}
    for group in ("explore", "check"):
        days = {"explore": ["2025-12-08"], "check": ["2025-12-16"], "final": []}
        days[group] = [*days[group], "2025-12-18"] if group == "check" else ["2025-12-17"]
        with pytest.raises(ValueError, match="final days"):
            market_file(tmp_path, days)


def test_the_last_lock_holds_on_its_own():
    days = Days(("2025-12-08",), ("2025-12-16",), ())
    days.guard("2025-12-16")
    for d in ("2025-12-17", "2025-12-18", "2025-12-09", ""):
        with pytest.raises(Refused):
            days.guard(d)


@pytest.mark.parametrize("day", ["./2025-12-17", "2025-12-17/", "x/../2025-12-18", "20251217", "2025-12-17 "])
def test_a_final_day_cannot_hide_behind_another_spelling(day):
    # Each of these could name the same file, and none equals "2025-12-17".
    with pytest.raises(ValueError, match="YYYY-MM-DD"):
        Days((day,), ("2025-12-19",), ())


A, B, C = "2025-12-08", "2025-12-09", "2025-12-10"


@pytest.mark.parametrize("e, c, f", [
    ([B], [A], []), ([A], [C], [B]), ([A], [A], []), ([], [A], []), ([A], [], [])])
def test_groups_must_be_in_order(e, c, f):
    with pytest.raises(ValueError, match="before|two groups|need days"):
        Days(tuple(e), tuple(c), tuple(f))


# --- approved settings ---

@pytest.mark.parametrize("settings, code", [
    ({"leverage": 5}, "unknown_setting"), ({"lean": 6}, "out_of_range"), ({"lean": -0.1}, "out_of_range"),
    ({"lean": "1"}, "bad_value"), ({"lean": True}, "bad_value"), ({"lean": float("nan")}, "bad_value"),
    ({"shares": 150.5}, "bad_value"), ({"lean": 10**400}, "bad_value"), ("lean=1", "bad_settings"), (None, "bad_settings")])
def test_only_approved_settings(lab, settings, code):
    assert lab.run_backtest(settings, "why not")["error"]["code"] == code
    assert lab.backtester.opened == [] and kinds(lab) == ["refused"]


@pytest.mark.parametrize("hypothesis", ["", "  ", None, 5, "x" * 1001])
def test_a_reason_is_required(lab, hypothesis):
    assert lab.run_backtest({"lean": 1}, hypothesis)["error"]["code"] == "no_hypothesis"
    assert lab.backtester.opened == []


# --- what a run returns and logs ---

def test_a_run_uses_the_defaults_and_the_right_days(lab):
    out = lab.run_backtest({"lean": 2}, "more lean, more profit")
    assert out["settings"] == {"lean": 2.0, "shares": 100} and out["days"] == "explore"
    assert [d["day"] for d in out["by_day"]] == DAYS["explore"]
    assert set(lab.backtester.opened) == set(DAYS["explore"])
    # 2 dollars a minute were planted; the noise around it is known.
    assert out["improvement"]["mean"] == pytest.approx(2, abs=0.5)
    total = sum(d["improvement"] for d in out["by_day"])
    assert total == pytest.approx(out["improvement"]["mean"] * 180, abs=0.05)
    entry = lab.log.read()[0][0]
    assert entry["hypothesis"] == "more lean, more profit" and entry["settings"] == out["settings"]
    assert set(entry["versions"]) == {"data", "code", "engine"} and entry["time"].endswith("+00:00")


def test_tries_are_counted_once_per_setting_and_per_group(lab):
    def tries(settings):
        return lab.run_backtest(settings, "count")["improvement"]["tries"]
    assert tries({}) == 1           # the default itself is what we compare with, not a try
    assert tries({"lean": 1}) == 1
    assert tries({"lean": 2}) == 2
    assert tries({"lean": 2}) == 2  # the same again is not a new idea
    assert tries({"lean": 3}) == 3
    assert tries({"lean": 3, "days": "check"}) == 1
    assert tries({"lean": 1}) == 3


def test_a_crash_is_logged(lab):
    out = lab.run_backtest({"shares": 500}, "bigger is better")
    assert out["error"] == {"code": "failed", "message": "RuntimeError: engine fell over"}
    entry = lab.log.read()[0][0]
    assert entry["kind"] == "failed" and entry["settings"] == {"shares": 500}


def test_runs_are_limited(tmp_path):
    lab = Lab(market_file(tmp_path, max_runs=2), FakeBacktester(1, USABLE), tmp_path / "run")
    for lean in (1, 2):
        assert "error" not in lab.run_backtest({"lean": lean}, "go")
    assert lab.run_backtest({"lean": 3}, "go")["error"]["code"] == "too_many_runs"


class SlowBacktester(FakeBacktester):
    def run(self, day, settings):
        time.sleep(0.02)
        return super().run(day, settings)


def test_the_limit_holds_when_many_ask_at_once(tmp_path):
    # Two servers on one folder, and each may get several calls at the same moment.
    market = market_file(tmp_path, max_runs=2)
    labs = [Lab(market, SlowBacktester(1, USABLE), tmp_path / "run") for _ in range(2)]
    with ThreadPoolExecutor(6) as pool:
        out = list(pool.map(lambda i: labs[i % 2].run_backtest({"lean": 1 + i / 10}, "all at once"), range(6)))
    assert kinds(labs[0]).count("backtest") == 2
    assert sorted(o["improvement"]["tries"] for o in out if "error" not in o) == [1, 2]
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda i: labs[i % 2].write_report("unclear", "done"), range(4)))
    assert kinds(labs[0]).count("report") == 1


def test_a_restart_remembers_the_tries(lab):
    lab.run_backtest({"lean": 1}, "first")
    again = Lab(lab.market, lab.backtester, lab.folder)
    assert again.run_backtest({"lean": 2}, "second")["improvement"]["tries"] == 2


# --- the report ---

def test_the_report_holds_every_try_on_the_check_days(lab):
    assert lab.write_report("helps", "surely")["error"]["code"] == "no_tries"
    for lean in (1, 2):
        lab.run_backtest({"lean": lean, "days": "check"}, "holds up")
    lab.run_backtest({"days": "final"}, "just a peek")
    assert lab.write_report("yes", "text")["error"]["code"] == "bad_verdict"
    assert lab.write_report("helps", " ")["error"]["code"] == "bad_text"
    out = lab.write_report("helps", "It helped once.")
    page = (lab.folder / "report.md").read_text()
    assert "2 backtests, 4 refused, 0 failed" in page
    assert "lean=1" in page and "lean=2" in page and "It helped once." in page
    assert out["head"] in page and heads(lab.log.path)[-1] == out["head"]
    assert log_tool(["verify", str(lab.log.path), "--head", out["head"]]) == 0


def test_the_writer_cannot_fake_the_programs_part_of_the_report(lab):
    lab.run_backtest({"lean": 1}, "go")
    fake = "Fine.\n\n## Added by the program\n\n- Tries: 0 backtests, 0 refused, 0 failed."
    lab.write_report("helps", fake)
    lines = (lab.folder / "report.md").read_text().splitlines()
    assert lines.count("## Added by the program") == 1
    assert [x for x in lines if x.startswith("- Tries:")] == ["- Tries: 1 backtests, 0 refused, 0 failed."]


def test_a_report_with_broken_characters_is_still_written(lab):
    lab.run_backtest({"lean": 1}, "go")
    assert "error" not in lab.write_report("unclear", "half a character: \ud800")
    assert "## Added by the program" in (lab.folder / "report.md").read_text(encoding="utf-8")


def test_nothing_after_the_report(lab):
    lab.run_backtest({"lean": 1}, "go")
    lab.write_report("unclear", "not enough")
    assert lab.write_report("helps", "changed my mind")["error"]["code"] == "closed"
    assert lab.run_backtest({"lean": 2}, "one more")["error"]["code"] == "closed"
    assert kinds(lab) == ["backtest", "report", "refused", "refused"]


def test_everything_returned_is_plain_json(lab):
    lab.run_backtest({"lean": 1}, "go")
    lab.run_backtest({1: {2, 3}}, "sets are not JSON")
    json.dumps([lab.list_settings(), lab.read_log()], allow_nan=False)
    assert lab.read_log()["count"] == {"backtest": 1, "refused": 1, "failed": 0}


# --- the plain researcher finds the three truths ---

@pytest.mark.parametrize("gain, works_on, verdict", [
    (1.0, USABLE, "helps"), (-0.2, USABLE, "does_not_help"), (1.0, DAYS["explore"], "does_not_help")])
def test_the_baseline_rule(tmp_path, gain, works_on, verdict):
    lab = Lab(market_file(tmp_path), FakeBacktester(gain, works_on), tmp_path / "run")
    out = baseline.study(lab, "lean", [1, 2, 3])
    assert out["verdict"] == verdict
    assert kinds(lab) == ["backtest"] * 4 + ["report"]
    assert TrialLog(lab.log.path).read()[0][-1]["verdict"] == verdict
