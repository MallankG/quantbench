import json
import stat
import sys

import pytest

from research.engine import ProgramBacktester, per_minute

ENGINE = {"symbol": "FLOW", "strategy": "maker_ofi", "from": "09:31", "to": "09:33",
          "fixed": {"fee_per_share": -0.002}}


def curve(*points):
    return [{"t": t, "after": v} for t, v in points]


def test_a_curve_cut_into_minutes():
    c = curve(("09:31:00", 0), ("09:31:30", 5), ("09:32:00", 3), ("09:32:30", 9), ("09:33:00", 10), ("09:33:01", 8))
    # The last point is the cost of closing the position. It belongs to the last minute.
    assert per_minute(c, "09:31", "09:33") == [3, 5]
    # Without a point at a full minute, the last one before it counts.
    assert per_minute(curve(("09:31:00", 1), ("09:31:59", 4), ("09:33:00", 6)), "09:31", "09:33") == [3, 2]


def test_minutes_add_up_to_the_days_profit():
    c = curve(*((f"09:{31 + i // 60:02}:{i % 60:02}", i * i % 17) for i in range(121)))
    assert sum(per_minute(c, "09:31", "09:33")) == c[-1]["after"] - c[0]["after"]


def test_a_curve_that_starts_late_is_an_error():
    with pytest.raises(ValueError):
        per_minute(curve(("09:33:00", 1)), "09:31", "09:33")


def program(tmp_path, body):
    path = tmp_path / "qb_backtest"
    path.write_text(f"#!{sys.executable}\nimport json, sys\n{body}\n")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return path


def test_what_the_program_is_asked(tmp_path):
    out = {"curve": curve(("09:31:00", 0), ("09:32:00", 1), ("09:33:00", 3)), "summary": {"fills": 4, "pnl_before": 2.5}}
    path = program(tmp_path, f"open({str(tmp_path / 'seen')!r}, 'w').write(json.dumps(sys.argv[1:]))\nprint({json.dumps(out)!r})")
    b = ProgramBacktester(path, tmp_path, ENGINE)
    r = b.run("2030-01-07", {"signal_move": 0.005})
    assert (r.profit, r.fills, r.before_costs) == ([1, 2], 4, 2.5)
    symbol, request, day = json.loads((tmp_path / "seen").read_text())
    assert symbol == "--symbol=FLOW" and day == str(tmp_path / "2030-01-07.itch")
    assert json.loads(request.removeprefix("--request=")) == {
        "strategy": "maker_ofi", "from": "09:31", "to": "09:33", "params": {"signal_move": 0.005}, "fee_per_share": -0.002}


def test_a_failing_program(tmp_path):
    path = program(tmp_path, "sys.exit('no such day')")
    with pytest.raises(RuntimeError, match="no such day"):
        ProgramBacktester(path, tmp_path, ENGINE).run("2030-01-07", {})
