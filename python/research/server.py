"""The research assistant's only door: an MCP server with exactly four tools.

MCP (Model Context Protocol) is a standard way to give an AI tool access to a
program. There is no language model in this repository: one connects from outside.

    python -m research.server --market planted/study-1/market.json --folder runs/study-1
"""
from __future__ import annotations

import argparse
import json
from typing import Any

from mcp.server.mcpserver import MCPServer
from mcp_types import ToolAnnotations

from research.lab import Lab, Market

INSTRUCTIONS = """You test ONE trading idea on made-up or old market data and report if it helps.
1. Call list_settings: it holds the idea, the settings you may change and the days you may use.
2. Use run_backtest. Say first what you expect and why. Every try is logged for ever, failures too.
3. Look around on the explore days. Then see if the best setting still helps on the check days.
4. End with write_report: helps, does_not_help or unclear, and why, with the numbers and the
   number of tries. An honest "does not help" is a good result."""


def make_server(lab: Lab) -> MCPServer:
    server = MCPServer("quantbench-research", instructions=INSTRUCTIONS, log_level="WARNING")
    # Text as well as structure: some clients only show the text.
    reads = ToolAnnotations(read_only_hint=True, open_world_hint=False)
    adds = ToolAnnotations(read_only_hint=False, destructive_hint=False, open_world_hint=False)

    @server.tool(annotations=reads)
    def list_settings() -> str:
        """The idea to test, the approved settings with their ranges, and the days that may be used."""
        return json.dumps(lab.list_settings())

    @server.tool(annotations=adds)
    def run_backtest(settings: Any, hypothesis: Any) -> str:
        """Runs one backtest. `settings`: approved names only, plus "days": "explore" or "check".
        Settings left out keep their default. `hypothesis`: what you expect to see, and why."""
        return json.dumps(lab.run_backtest(settings, hypothesis))

    @server.tool(annotations=reads)
    def read_log() -> str:
        """Every try so far, with refusals and failures."""
        return json.dumps(lab.read_log())

    @server.tool(annotations=adds)
    def write_report(verdict: Any, text: Any) -> str:
        """Ends the study. `verdict`: helps, does_not_help or unclear. `text`: the reasons, with
        numbers. The program adds the number of tries itself. No more runs after this."""
        return json.dumps(lab.write_report(verdict, text))

    return server


def main() -> None:
    p = argparse.ArgumentParser(description="MCP server of the research assistant (stdio).")
    p.add_argument("--market", required=True, help="market.json: the idea, days and settings")
    p.add_argument("--folder", required=True, help="where the log and the report go")
    a = p.parse_args()
    from research.engine import open_backtester  # late, so that tests need no engine
    market = Market.load(a.market)
    make_server(Lab(market, open_backtester(market), a.folder)).run()


if __name__ == "__main__":
    main()
