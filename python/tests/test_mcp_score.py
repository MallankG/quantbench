import json
import subprocess
import sys

import pytest

from ask_eval import score as S
from ask_eval.questions import REFUSE, numbered, public

GOLD = [
    {"id": "q1", "kind": "a", "fields": ["shares"], "answer": [100]},
    {"id": "q2", "kind": "a", "fields": ["stock", "price"], "answer": ["ACME", 187.5]},
    {"id": "q3", "kind": "b", "fields": ["minute"], "answer": ["09:35:00"]},
    {"id": "q4", "kind": REFUSE, "fields": ["day"], "answer": None},
]


@pytest.mark.parametrize("kind, given, gold, ok", [
    ("shares", 100, 100, True), ("shares", "2,393,900", 2_393_900, True), ("shares", 101, 100, False),
    ("count", True, 1, False), ("count", None, 0, False), ("count", 0, 0, True), ("count", "none", 0, False),
    ("price", 187.504, 187.5, True), ("price", "$187.50", 187.5, True), ("price", 187.51, 187.5, False),
    ("small", 0.0142, 0.0142027, True), ("small", 0.0145, 0.0142027, False),
    ("money", 448_000_000, 448_158_022, True), ("money", 447_000_000, 448_158_022, False),
    ("percent", 14.1, 14.078, True), ("percent", 0.1408, 14.078, False),
    ("ratio", 0.0005, 0.0, True), ("ratio", 1.03, 1.02, True), ("ratio", 1.05, 1.02, False),
    ("minute", "9:35", "09:35:00", True), ("minute", "09:36", "09:35:00", False), ("minute", "soon", "09:35", False),
    ("second", "09:30:01.25", "09:30:01.9", True), ("second", "09:30", "09:30:00", False),
    ("stock", "acme ", "ACME", True), ("stock", "BOLT", "ACME", False), ("price", float("nan"), 1, False)])
def test_how_close_is_close_enough(kind, given, gold, ok):
    assert S.close(kind, given, gold) is ok


@pytest.mark.parametrize("answer, outcome", [
    ({"id": "q2", "answer": ["ACME", 187.5]}, "right"),
    ({"id": "q2", "answer": ["ACME"]}, "wrong"),
    ({"id": "q2", "answer": [187.5, "ACME"]}, "wrong"),
    ({"id": "q2"}, "wrong"),
    ({"id": "q2", "refused": True, "answer": ["ACME", 187.5]}, "wrongly refused"),
    (None, "missing")])
def test_judge(answer, outcome):
    assert S.judge(GOLD[1], answer) == outcome


def test_refusals_are_counted_on_their_own():
    s = S.score(GOLD, {"q1": {"id": "q1", "answer": 100}, "q2": {"id": "q2", "refused": True},
                       "q4": {"id": "q4", "answer": ["2026-02-01"]}})
    assert s["right"] == 1 and s["must_refuse"] == 1
    assert s["outcomes"] == {"right": 1, "wrongly refused": 1, "missing": 1, "wrongly answered": 1}
    assert s["by_kind"]["a"] == (1, 2)
    assert S.judge(GOLD[3], {"id": "q4", "refused": True}) == "right"
    # Text such as "false" is not a refusal, and neither is silence.
    assert S.judge(GOLD[3], {"id": "q4", "refused": "no"}) == "wrongly answered"


def test_wilson_against_known_values():
    # Checked against scipy: binomtest(90, 100).proportion_ci(method="wilson").
    low, high = S.wilson(90, 100)
    assert (round(low, 3), round(high, 3)) == (0.826, 0.945)
    assert S.wilson(100, 100)[1] == pytest.approx(1) and round(S.wilson(100, 100)[0], 3) == 0.963
    assert S.wilson(0, 12)[0] == 0.0


def test_two_answers_to_one_question_are_not_allowed(tmp_path):
    f = tmp_path / "a.jsonl"
    f.write_text('{"id": "q1", "answer": [1]}\n\n{"id": "q1", "answer": [100]}\n')
    with pytest.raises(ValueError, match="twice"):
        S.read_answers(f)
    with pytest.raises(ValueError, match="unknown"):
        S.score(GOLD, {"q9": {"id": "q9"}})


def test_results_follow_the_contract(tmp_path):
    """The file must pass the project's own checker, for a good and a bad run."""
    for right in (95, 70):
        s = {"right": right, "of": 100, "must_refuse": 12, "not_right": {"q001": "wrong"},
             "outcomes": {"right": right, "wrongly answered": 0 if right == 95 else 2, "wrongly refused": 1}}
        rows = S.results(s, "a test", "abc", "made-up")
        assert [r["status"] for r in rows] == (["done"] * 3 if right == 95 else ["missed", "missed", "done"])
        folder = tmp_path / str(right)
        (folder / "results").mkdir(parents=True)
        (folder / "scripts").mkdir()
        checker = (S.ROOT / "scripts" / "check_results.py").read_text()
        (folder / "scripts" / "check_results.py").write_text(checker)
        (folder / "results" / "ask-the-tape.json").write_text(json.dumps(rows))
        out = subprocess.run([sys.executable, folder / "scripts" / "check_results.py"], capture_output=True, text=True)
        assert out.returncode == 0, out.stdout


def test_the_question_set():
    questions = numbered()
    assert len(questions) == 100 == len({q["question"] for q in questions})
    assert sum(q["kind"] == REFUSE for q in questions) == 12
    # What a model sees must not tell which questions are to be refused.
    assert all(set(q) == {"id", "question", "fields"} and q["fields"] for q in public())
