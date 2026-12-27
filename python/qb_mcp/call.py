"""Calls one tool of an MCP server from the command line, then stops the server.

For people, scripts and assistants that can run a command but cannot attach an
MCP server themselves:

    python -m qb_mcp.call [--tool NAME --args JSON] -- python -m qb_mcp.server --db DIR

Without --tool it lists the tools. `--args -` reads the JSON from standard input.
"""
from __future__ import annotations

import argparse
import json
import os
import sys

import anyio
from mcp.client import Client
from mcp.client.stdio import StdioServerParameters, stdio_client


async def call(command: list[str], tool: str | None = None, args: dict | None = None) -> str:
    # The server gets our environment, so that PYTHONPATH reaches it.
    server = StdioServerParameters(command=command[0], args=command[1:], env=dict(os.environ))
    async with Client(stdio_client(server)) as client:
        if tool is None:
            tools = (await client.list_tools()).tools
            return json.dumps([{"name": t.name, "description": t.description, "input": t.input_schema}
                               for t in tools], indent=1)
        answer = await client.call_tool(tool, args or {})
        return "\n".join(c.text for c in answer.content if c.type == "text")


def main() -> None:
    p = argparse.ArgumentParser(description="One call to an MCP server started by the command after --.")
    p.add_argument("--tool")
    p.add_argument("--args", default="{}")
    p.add_argument("server", nargs="+")
    a = p.parse_args()
    args = json.loads(sys.stdin.read() if a.args == "-" else a.args)
    print(anyio.run(call, a.server, a.tool, args))


if __name__ == "__main__":
    main()
