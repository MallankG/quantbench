"""Ask the tape: an MCP server with three read-only tools.

MCP (Model Context Protocol) is a standard way to give an AI tool access to a
program. There is no language model in this repository: one connects from outside,
turns a question into a query plan, and the C++ engine checks and runs that plan.

    python -m qb_mcp.server --query build/apps/qb_query --db engine/demo-db
    python -m qb_mcp.server --url http://localhost:8080
"""
from __future__ import annotations

import argparse
import datetime
import json
import pathlib
from typing import Annotated, Any

from mcp.server.mcpserver import MCPServer
from mcp_types import ToolAnnotations
from pydantic import Field

from qb_mcp.engine import CommandEngine, Engine, HttpEngine

DEFAULT_ROWS, MOST_ROWS = 50, 1_000
Plan = Annotated[Any, Field(json_schema_extra={"type": "object"})]  # the engine does the checking

INSTRUCTIONS = """Answers questions about a tick database: every market event of a few stocks.
1. Call list_data first: tables, columns, units, days, stocks, and the house rules for loose words
   such as "volume" and "average spread". Follow those rules.
2. Write a plan and call run_query. If the engine refuses it, read the message: it names the valid
   choices. Then fix the plan.
3. If the data cannot answer the question, call refuse. Never guess, and never answer a different
   question instead without saying so.
Give the answer with its unit, and show the plan that was run."""


class Tape:
    """What the three tools do, apart from MCP so that it can be tested on its own."""

    def __init__(self, engine: Engine, transcript: str | None = None):
        self.engine = engine
        self.dictionary = json.loads((pathlib.Path(__file__).parent / "dictionary.json").read_text())
        self.transcript = pathlib.Path(transcript) if transcript else None

    def list_data(self) -> dict:
        """The dictionary, plus the days and stocks that are really there."""
        live = self.engine.schema()
        if "error" in live:
            return live
        return {"days": live["days"], "symbols": live["symbols"], **self.dictionary}

    def run_query(self, plan: object, max_rows: object = DEFAULT_ROWS) -> dict:
        if isinstance(plan, str):  # some clients send objects as text
            try:
                plan = json.loads(plan)
            except ValueError:
                plan = None
        if not isinstance(plan, dict):
            return {"error": {"code": "bad_plan", "message": "The plan must be a JSON object."}}
        if isinstance(max_rows, bool) or not isinstance(max_rows, int) or not 1 <= max_rows <= MOST_ROWS:
            return {"error": {"code": "bad_max_rows", "message": f"max_rows must be 1 to {MOST_ROWS}."}}
        answer = self.engine.query(plan)
        if "error" in answer:
            return answer
        rows = answer["rows"]
        out = {
            "columns": answer["columns"],
            "rows": rows[:max_rows],
            "row_count": len(rows),
            "rows_read": answer["stats"]["rows_scanned"],
            "rows_matched": answer["stats"]["rows_matched"],
            "plan": answer["plan"],
            "notes": list(answer.get("notes", [])),
        }
        if len(rows) > max_rows:
            out["notes"].append(f"Only the first {max_rows} of {len(rows)} rows are shown. "
                                "Sum or group in the plan, or raise max_rows.")
        return out

    def refuse(self, reason: object, missing: object) -> dict:
        return {"refused": True, "reason": str(reason)[:1_000], "missing": str(missing)[:300]}

    def note(self, tool: str, args: dict, answer: dict) -> None:
        """Keeps what was asked and answered, for the scorer. Rows are left out."""
        if not self.transcript:
            return
        line = {"time": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
                "tool": tool, "args": args, "error": answer.get("error")}
        with self.transcript.open("a") as f:
            f.write(json.dumps(line, default=str) + "\n")


def make_server(tape: Tape) -> MCPServer:
    server = MCPServer("quantbench-ask-the-tape", instructions=INSTRUCTIONS, log_level="WARNING")
    reads = ToolAnnotations(read_only_hint=True, open_world_hint=False)

    def answer(tool: str, args: dict, out: dict) -> str:
        tape.note(tool, args, out)
        return json.dumps(out)

    @server.tool(annotations=reads)
    def list_data() -> str:
        """The days, stocks, tables and columns that exist, what each means, its unit and its traps,
        the house rules for loose words, and how to write a plan. Call this first."""
        return answer("list_data", {}, tape.list_data())

    @server.tool(annotations=reads)
    def run_query(plan: Plan, max_rows: int = DEFAULT_ROWS) -> str:
        """Runs one query plan (JSON, see list_data) on the C++ engine. Returns the columns, the
        rows (50 at most unless you ask for more), how many rows were read and matched, the plan
        as run, and notes. A plan with a wrong name comes back with the valid choices."""
        return answer("run_query", {"plan": plan, "max_rows": max_rows}, tape.run_query(plan, max_rows))

    @server.tool(annotations=reads)
    def refuse(reason: str, missing: str) -> str:
        """Use this when the data cannot answer the question. `reason`: one or two plain sentences.
        `missing`: what would be needed, such as "earnings dates"."""
        return answer("refuse", {"reason": reason, "missing": missing}, tape.refuse(reason, missing))

    return server


def main() -> None:
    p = argparse.ArgumentParser(description="MCP server of Ask the tape (stdio).")
    p.add_argument("--query", help="path of the qb_query program (needs --db)")
    p.add_argument("--db", help="folder of the tick database")
    p.add_argument("--url", help="address of a running qb_server, instead of --query and --db")
    p.add_argument("--transcript", help="add every call to this JSON lines file")
    a = p.parse_args()
    if bool(a.url) == bool(a.query and a.db):
        p.error("give either --url, or --query and --db")
    engine = HttpEngine(a.url) if a.url else CommandEngine(a.query, a.db)
    make_server(Tape(engine, a.transcript)).run()


if __name__ == "__main__":
    main()
