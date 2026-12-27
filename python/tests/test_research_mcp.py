"""The research server, spoken to the way an outside client does."""
import json

import anyio
from mcp.client import Client
from research_fake import DAYS, FakeBacktester, market_file

from research.lab import Lab
from research.server import make_server


def test_exactly_four_tools_and_a_whole_study(tmp_path):
    lab = Lab(market_file(tmp_path), FakeBacktester(1.0, DAYS["explore"] + DAYS["check"]), tmp_path / "run")

    async def talk():
        async with Client(make_server(lab)) as c:
            async def ask(tool, **args):
                return json.loads((await c.call_tool(tool, args)).content[0].text)
            tools = {t.name for t in (await c.list_tools()).tools}
            assert tools == {"list_settings", "run_backtest", "read_log", "write_report"}
            info = await ask("list_settings")
            assert info["days"]["explore"]["dates"] == DAYS["explore"]
            # Nothing says how the final days are called, and asking for them is refused.
            assert not any(d in json.dumps(info) for d in DAYS["final"])
            out = await ask("run_backtest", settings={"days": DAYS["final"][0]}, hypothesis="peek")
            assert out["error"]["code"] == "final_days"
            out = await ask("run_backtest", settings='{"lean": 2, "days": "check"}', hypothesis="holds")
            assert out["improvement"]["mean"] > 1
            assert (await ask("write_report", verdict="helps", text="yes"))["tries"]["backtest"] == 1
            # A wrong type must not be stopped before it reaches the log.
            assert (await ask("write_report", verdict=5, text=None))["error"]["code"] == "bad_verdict"
            # Nor may a request that is hard to read or to print slip past it.
            for odd in ({"lean": 10**5000}, '{"days": ' + "[" * 90_000 + "]" * 90_000 + "}"):
                assert "error" in await ask("run_backtest", settings=odd, hypothesis="odd")
            log = await ask("read_log")
            assert [e["kind"] for e in log["entries"]] == ["refused", "backtest", "report", "refused", "refused", "refused"]
    anyio.run(talk)
    assert set(lab.backtester.opened) == set(DAYS["check"])
