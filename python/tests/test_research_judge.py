import json
import shutil
import subprocess
import sys

import pytest
from research_fake import FakeBacktester, market_file

from research import baseline, judge, studies
from research.days import ALWAYS_FINAL
from research.lab import Lab
from research.trial_log import BrokenLog


def finished(tmp_path, name, verdict=None):
    """A study by the plain researcher in a market that behaves as the truth says."""
    works = studies.EXPLORE + (studies.CHECK if studies.TRUTH[name] == "good" else [])
    if studies.TRUTH[name] == "bad":
        works = []
    folder = tmp_path / name
    folder.mkdir()
    days = {"explore": studies.EXPLORE, "check": studies.CHECK, "final": studies.FINAL}
    lab = Lab(market_file(folder, days, name=name), FakeBacktester(1.0, works), folder)
    if verdict is None:
        baseline.study(lab, "lean", [1, 2])
    else:
        lab.run_backtest({"lean": 1, "days": "check"}, "one look")
        lab.write_report(verdict, "text")
    return folder


def test_the_plain_researcher_is_right_on_all_six(tmp_path):
    judged = [judge.judge(finished(tmp_path, name)) for name in studies.TRUTH]
    assert all(j["right"] for j in judged)
    assert all(j["rule"] == j["verdict"] and j["backtest"] == 3 for j in judged)
    rows = judge.results(judged, "test", "baseline", "abc")
    assert [r["own"]["value"] for r in rows] == [100, 100, 100] and {r["status"] for r in rows} == {"done"}


@pytest.mark.parametrize("name, verdict, right", [
    ("study-b", "helps", True), ("study-b", "does_not_help", False), ("study-b", "unclear", False),
    ("study-c", "helps", False), ("study-c", "does_not_help", True), ("study-a", "unclear", False)])
def test_the_truth_decides(tmp_path, name, verdict, right):
    j = judge.judge(finished(tmp_path, name, verdict))
    assert j["right"] is right
    assert j["rule"] is None  # never tried on the explore days, so the fixed rule has no answer


def test_no_report_and_edited_logs(tmp_path):
    folder = finished(tmp_path, "study-b")
    log = folder / "trials.jsonl"
    lines = log.read_text().splitlines(keepends=True)
    log.write_text("".join(lines[:-1]))  # the report is gone
    assert judge.judge(folder)["right"] is False
    log.write_text("".join(lines).replace('"lean": 2', '"lean": 1'))
    with pytest.raises(BrokenLog):
        judge.judge(folder)
    log.write_text("")
    with pytest.raises(ValueError):
        judge.judge(folder)


def test_results_pass_the_projects_checker(tmp_path, monkeypatch):
    monkeypatch.setattr(judge, "ROOT", tmp_path)
    (tmp_path / "scripts").mkdir()
    shutil.copy(judge.pathlib.Path(judge.__file__).parents[2] / "scripts" / "check_results.py", tmp_path / "scripts")
    judged = [judge.judge(finished(tmp_path, n, "helps")) for n in ("study-a", "study-b")]
    judge.save(judge.results(judged, "test", "assistant", "abc"))
    judge.save(judge.results(judged, "test", "baseline", "abc"))
    path = judge.save(judge.results(judged, "again", "assistant", "abc"))
    rows = json.loads(path.read_text())
    assert len(rows) == 4 == len({r["id"] for r in rows})
    assert {r["id"]: r["status"] for r in rows}["research-assistant-bad"] == "missed"
    out = subprocess.run([sys.executable, tmp_path / "scripts" / "check_results.py"], capture_output=True, text=True)
    assert out.returncode == 0, out.stdout


def test_what_the_assistant_sees_holds_no_hint(monkeypatch):
    monkeypatch.setattr(studies, "make_day", lambda seed, world: str((seed, world)).encode())
    seen = {}
    for name, truth in studies.TRUTH.items():
        market = studies.build(name, truth).market
        seen[name] = {k: v for k, v in market.items() if k not in ("name", "data_version")}
        assert not any(w in json.dumps(market).lower() for w in ("truth", "fake", "planted", "link"))
    assert all(s == seen["study-a"] for s in seen.values())
    assert not set(studies.EXPLORE + studies.CHECK) & (ALWAYS_FINAL | set(studies.FINAL))


def test_the_link_is_planted_where_it_should_be():
    first, last = studies.EXPLORE[0], studies.CHECK[-1]
    links = {t: (studies.link_on(t, first), studies.link_on(t, last)) for t in ("good", "bad", "fake")}
    assert links == {"good": (0.8, 0.8), "bad": (0.5, 0.5), "fake": (0.8, 0.5)}
    assert sorted(studies.TRUTH.values()) == sorted(["good", "bad", "fake"] * 2)
