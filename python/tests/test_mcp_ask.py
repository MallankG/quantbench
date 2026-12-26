"""Ask the tape, spoken to the way an outside client does. The engine is a small stand-in."""
import json
import stat
import sys
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

import anyio
import pytest
from mcp.client import Client

from qb_mcp.call import call
from qb_mcp.engine import CommandEngine, HttpEngine
from qb_mcp.server import Tape, make_server

ANSWER = {"columns": [{"name": "n", "type": "int"}], "rows": [[i] for i in range(120)],
          "stats": {"rows_scanned": 500, "rows_matched": 120}, "notes": ["from the engine"]}
SCHEMA = {"days": ["2026-01-05"], "symbols": ["ACME"], "tables": []}
REFUSAL = {"error": {"code": "unknown_column", "message": "There is no column \"client\".", "choices": ["qty"]}}


class FakeEngine:
    def __init__(self):
        self.plans = []

    def schema(self):
        return SCHEMA

    def query(self, plan):
        self.plans.append(plan)
        if plan.get("select") == ["client"]:
            return REFUSAL
        return {**ANSWER, "plan": {**plan, "limit": 1000}}


def talk(server, *calls):
    async def run():
        async with Client(server) as c:
            tools = {t.name: t for t in (await c.list_tools()).tools}
            assert set(tools) == {"list_data", "run_query", "refuse"}
            assert all(t.annotations.read_only_hint for t in tools.values())
            return [json.loads((await c.call_tool(name, args)).content[0].text) for name, args in calls]
    return anyio.run(run)


def test_a_conversation(tmp_path):
    engine, log = FakeEngine(), tmp_path / "calls.jsonl"
    data, rows, more, bad, no = talk(
        make_server(Tape(engine, str(log))),
        ("list_data", {}), ("run_query", {"plan": {"table": "trades"}}),
        ("run_query", {"plan": {"table": "trades"}, "max_rows": 200}),
        ("run_query", {"plan": {"select": ["client"]}}),
        ("refuse", {"reason": "The tape has no names.", "missing": "client names"}))
    assert data["days"] == ["2026-01-05"] and data["tables"]["quotes"]["columns"]["spread"]["unit"] == "dollars"
    assert len(rows["rows"]) == 50 and rows["row_count"] == 120
    assert rows["rows_read"] == 500 and rows["rows_matched"] == 120
    assert rows["plan"] == {"table": "trades", "limit": 1000}  # as run, not as asked
    assert rows["notes"][0] == "from the engine" and "first 50 of 120" in rows["notes"][1]
    assert len(more["rows"]) == 120 and more["notes"] == ["from the engine"]
    assert bad == REFUSAL  # the engine's own words, with the valid choices
    assert no == {"refused": True, "reason": "The tape has no names.", "missing": "client names"}
    lines = [json.loads(line) for line in log.read_text().splitlines()]
    assert [x["tool"] for x in lines] == ["list_data", "run_query", "run_query", "run_query", "refuse"]
    assert lines[3]["error"]["code"] == "unknown_column" and "rows" not in log.read_text().replace("max_rows", "")


@pytest.mark.parametrize("plan", ["not json", "[1]", 5, None, ["table"]])
def test_a_plan_that_is_no_object_never_reaches_the_engine(plan):
    engine = FakeEngine()
    assert Tape(engine).run_query(plan)["error"]["code"] == "bad_plan" and engine.plans == []


def test_a_plan_may_come_as_text():
    engine = FakeEngine()
    Tape(engine).run_query('{"table": "quotes"}')
    assert engine.plans == [{"table": "quotes"}]


@pytest.mark.parametrize("rows", [0, 1001, True, "5"])
def test_max_rows(rows):
    assert Tape(FakeEngine()).run_query({}, rows)["error"]["code"] == "bad_max_rows"


# --- the two ways to the real engine ---

def program(tmp_path, body):
    path = tmp_path / "qb_query"
    path.write_text(f"#!{sys.executable}\nimport json, sys, time\nargs = sys.argv[1:]\n{body}\n")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return str(path)


def test_the_command_gets_the_plan_on_standard_input(tmp_path):
    engine = CommandEngine(program(tmp_path, "print(json.dumps({'args': args, 'got': sys.stdin.read()}))"), "my db")
    out = engine.query({"table": "x; rm -rf /"})
    assert out["args"] == ["--db", "my db", "--plan", "-"] and json.loads(out["got"]) == {"table": "x; rm -rf /"}
    assert engine.schema()["args"] == ["--db", "my db", "--schema"]


@pytest.mark.parametrize("body, code", [
    ("sys.exit('out of memory')", "engine_failed"), ("print('hello')", "engine_failed"), ("time.sleep(9)", "too_slow")])
def test_a_broken_engine_gives_an_error_not_a_crash(tmp_path, body, code):
    out = CommandEngine(program(tmp_path, body), "db", seconds=0.5).query({})
    assert out["error"]["code"] == code


def test_plans_that_are_too_large_or_not_json(tmp_path):
    engine = CommandEngine(str(tmp_path / "none"), "db")
    assert engine.query({})["error"]["code"] == "no_engine"
    assert engine.query({"a": "x" * 70_000})["error"]["code"] == "bad_plan"
    assert engine.query({"a": float("inf")})["error"]["code"] == "bad_plan"


def test_the_web_server():
    class Handler(BaseHTTPRequestHandler):
        def answer(self, status, body):
            self.send_response(status)
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            self.answer(200, json.dumps({"path": self.path}).encode())

        def do_POST(self):
            got = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            if got == {"break": 1}:
                self.answer(502, b"<html>")
            else:
                self.answer(400, json.dumps(REFUSAL).encode())

        def log_message(self, *_):
            pass

    server = HTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        engine = HttpEngine(f"http://127.0.0.1:{server.server_port}/")
        assert engine.schema() == {"path": "/api/schema"}
        assert engine.query({"select": ["client"]}) == REFUSAL
        assert engine.query({"break": 1})["error"]["code"] == "engine_failed"
    finally:
        server.shutdown()
        server.server_close()
    assert engine.query({})["error"]["code"] == "no_engine"


def test_over_real_standard_input_and_output(tmp_path, monkeypatch):
    """The whole road: our command line client starts the server, which starts the engine."""
    import pathlib
    monkeypatch.setenv("PYTHONPATH", str(pathlib.Path(__file__).resolve().parent.parent))
    fake = program(tmp_path, f"print({json.dumps(json.dumps(SCHEMA))})")
    command = [sys.executable, "-m", "qb_mcp.server", "--query", fake, "--db", str(tmp_path)]
    tools = json.loads(anyio.run(call, command))
    assert {t["name"] for t in tools} == {"list_data", "run_query", "refuse"}
    assert json.loads(anyio.run(call, command, "list_data", {}))["symbols"] == ["ACME"]
