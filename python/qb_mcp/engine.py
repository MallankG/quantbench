"""Two ways to reach the C++ query engine: its command line program, or its web server.

Both take the plan of docs/CONTRACTS.md section 3 and give back the engine's own
answer. No plan is checked or changed here: the engine knows the rules best.
"""
from __future__ import annotations

import json
import pathlib
import subprocess
from typing import Protocol

import httpx

MAX_PLAN = 64 * 1024  # bytes, the same limit as the web server


class Engine(Protocol):
    def query(self, plan: dict) -> dict: ...
    def schema(self) -> dict: ...


def _error(code: str, message: str) -> dict:
    return {"error": {"code": code, "message": message}}


def _encode(plan: object) -> bytes | None:
    try:
        text = json.dumps(plan, allow_nan=False).encode()
    except (TypeError, ValueError):
        return None
    return text if len(text) <= MAX_PLAN else None


class CommandEngine:
    """Starts qb_query once per question. Nothing keeps running in between."""

    def __init__(self, program: str, db: str, seconds: float = 60):
        self.program, self.db, self.seconds = str(pathlib.Path(program).resolve()), db, seconds

    def _run(self, *args: str, given: bytes = b"") -> dict:
        try:
            p = subprocess.run([self.program, "--db", self.db, *args], input=given,
                               capture_output=True, timeout=self.seconds)
        except subprocess.TimeoutExpired:
            return _error("too_slow", f"The engine took more than {self.seconds:g} seconds.")
        except OSError as e:
            return _error("no_engine", f"Cannot start the engine: {e.strerror}.")
        try:
            return json.loads(p.stdout)
        except ValueError:
            why = p.stderr.decode(errors="replace").strip()[:300]
            return _error("engine_failed", f"The engine stopped with code {p.returncode}. {why}".strip())

    def query(self, plan: dict) -> dict:
        text = _encode(plan)
        if text is None:
            return _error("bad_plan", "The plan must be plain JSON of at most 64 KB.")
        return self._run("--plan", "-", given=text)

    def schema(self) -> dict:
        return self._run("--schema")


class HttpEngine:
    """Asks a running qb_server."""

    def __init__(self, url: str, seconds: float = 60):
        self.client = httpx.Client(base_url=url.rstrip("/"), timeout=seconds)

    def _ask(self, method: str, path: str, body: bytes | None = None) -> dict:
        try:
            r = self.client.request(method, path, content=body, headers={"Content-Type": "application/json"})
        except httpx.HTTPError as e:
            return _error("no_engine", f"Cannot reach the engine: {type(e).__name__}.")
        try:
            return r.json()
        except ValueError:
            return _error("engine_failed", f"The engine answered with status {r.status_code} and no JSON.")

    def query(self, plan: dict) -> dict:
        text = _encode(plan)
        if text is None:
            return _error("bad_plan", "The plan must be plain JSON of at most 64 KB.")
        return self._ask("POST", "/api/query", text)

    def schema(self) -> dict:
        return self._ask("GET", "/api/schema")
