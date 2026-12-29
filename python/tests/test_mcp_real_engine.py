"""Against the C++ programs, when they are built (cmake --build engine/build --target
qb_query qb_make_demo qb_backtest). Skipped otherwise."""
import json
import pathlib
import subprocess
import sys

import pytest

from ask_eval import build
from ask_eval.questions import D1, REFUSE, public
from qb_mcp.engine import CommandEngine
from qb_mcp.server import Tape

APPS = pathlib.Path(__file__).resolve().parents[2] / "engine" / "build" / "apps"
pytestmark = pytest.mark.skipif(not (APPS / "qb_query").exists() or not (APPS / "qb_make_demo").exists(),
                                reason="the C++ programs are not built")
FOLDER = pathlib.Path(build.__file__).parent


@pytest.fixture(scope="module")
def db(tmp_path_factory):
    path = tmp_path_factory.mktemp("demo")
    subprocess.run([APPS / "qb_make_demo", "--out", path], check=True, capture_output=True)
    return str(path)


@pytest.fixture(scope="module")
def engine(db):
    return CommandEngine(str(APPS / "qb_query"), db)


def test_the_dictionary_agrees_with_the_engine(engine):
    """Same tables, same columns, same units. The words may differ."""
    live = {t["name"]: {c["name"]: c["unit"] for c in t["columns"]} for t in engine.schema()["tables"]}
    ours = json.loads((FOLDER.parent / "qb_mcp" / "dictionary.json").read_text())
    assert {t: {c: d["unit"] for c, d in table["columns"].items()} for t, table in ours["tables"].items()} == live
    out = Tape(engine).run_query(ours["plan"]["example"])
    assert out["row_count"] == 1 and out["columns"][1]["name"] == "avg_spread"


@pytest.mark.parametrize("plan, code", [
    ({"table": "trades", "day": D1, "symbol": "ACME", "select": ["client"]}, "unknown_column"),
    ({"table": "trades", "day": "2026-01-02", "symbol": "ACME", "select": ["qty"]}, "unknown_day"),
    ({"table": "trades", "day": D1, "symbol": "AAPL", "select": ["qty"]}, "unknown_symbol")])
def test_the_engine_says_no_and_names_the_choices(engine, plan, code):
    error = Tape(engine).run_query(plan)["error"]
    assert error["code"] == code and error["choices"]


def test_the_question_files_are_up_to_date():
    seen = json.loads((FOLDER / "questions_public.json").read_text())
    gold = json.loads((FOLDER / "gold.json").read_text())
    assert seen["questions"] == public() and seen["data"] == gold["data"]
    assert [{k: q[k] for k in ("id", "question", "fields")} for q in gold["questions"]] == public()
    assert [q["answer"] is None for q in gold["questions"]] == [q["kind"] == REFUSE for q in gold["questions"]]


def test_more_companies_leave_the_first_three_alone(db, tmp_path):
    """The gold answers hold for the public site too, which has twelve companies."""
    subprocess.run([APPS / "qb_make_demo", "--out", tmp_path, "--stocks", "12"], check=True, capture_output=True)
    three, twelve = ({p.relative_to(root): p.read_bytes() for p in pathlib.Path(root).rglob("*.qbt")} for root in (db, tmp_path))
    assert len({p.parts[1] for p in twelve}) == 13  # the twelve, and the market's own events
    assert three and all(twelve[p] == rows for p, rows in three.items())


def test_both_ways_agree_on_a_fresh_database(db, monkeypatch, capsys):
    monkeypatch.setattr(sys, "argv", ["build", "--query", str(APPS / "qb_query"), "--db", db])
    assert build.main() == 0
    assert "88 of 88 agree" in capsys.readouterr().out


def test_the_prepared_questions_for_the_site(engine):
    prepared = json.loads((APPS.parents[1] / "ask" / "prepared.json").read_text())
    assert len({q["id"] for q in prepared}) == len(prepared) >= 14
    refused = [q for q in prepared if q.get("refused")]
    assert len(refused) == 1
    for q in prepared:
        out = engine.query(q["plan"])
        assert ("error" in out) == bool(q.get("refused")), q["id"]
        assert q["question"] and q["note"]
        if "rows" in out:
            assert 1 <= len(out["rows"]) <= 60, q["id"]
