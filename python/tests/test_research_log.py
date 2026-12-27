import multiprocessing
import os

import pytest

from research.trial_log import START, BrokenLog, TrialLog, heads, main


@pytest.fixture
def log(tmp_path):
    log = TrialLog(tmp_path / "trials.jsonl")
    for i in range(5):
        log.append("backtest", settings={"a": i}, result=i / 3)
    return log


def test_every_line_points_at_the_one_before(log):
    entries, head = log.read()
    assert [e["n"] for e in entries] == [1, 2, 3, 4, 5]
    assert [e["previous"] for e in entries] == [START, *heads(log.path)[:-1]]
    assert head == heads(log.path)[-1]
    assert main(["verify", str(log.path), "--head", heads(log.path)[2]]) == 0


def edit(log, change):
    lines = log.path.read_bytes().splitlines(keepends=True)
    log.path.write_bytes(b"".join(change(lines)))


@pytest.mark.parametrize("change", [
    lambda x: [x[0].replace(b'"a": 0', b'"a": 9'), *x[1:]],
    lambda x: x[:2] + x[3:],                  # one line gone
    lambda x: x[1:],                          # the first line gone
    lambda x: [x[1], x[0], *x[2:]],           # swapped
    lambda x: [*x[:3], x[2], *x[3:]],         # one line twice
    lambda x: [*x[:-1], x[-1][:-5]],          # cut off in the middle
    lambda x: [*x, b"hello\n"],
    lambda x: [*x, b"[1]\n"],
])
def test_edits_are_found(log, change):
    edit(log, change)
    with pytest.raises(BrokenLog):
        log.read()
    with pytest.raises(BrokenLog):  # and nothing is added on top of a broken log
        log.append("backtest")
    assert main(["verify", str(log.path)]) == 1


def test_a_shorter_log_is_found_with_a_noted_head(log):
    head = heads(log.path)[-1]
    edit(log, lambda x: x[:3])
    assert main(["verify", str(log.path)]) == 0  # the chain alone cannot see it
    assert main(["verify", str(log.path), "--head", head]) == 1


def test_a_random_changed_byte_is_found(log):
    good = log.path.read_bytes()
    last_line = good.rstrip(b"\n").rfind(b"\n") + 1
    for at in range(0, last_line, 7):
        log.path.write_bytes(good[:at] + bytes([good[at] ^ 1]) + good[at + 1:])
        with pytest.raises(BrokenLog):
            log.read()


def _many(path):
    for _ in range(40):
        TrialLog(path).append("backtest", pid=os.getpid())


def test_two_writers_keep_one_chain(tmp_path):
    path = tmp_path / "shared.jsonl"
    jobs = [multiprocessing.get_context("spawn").Process(target=_many, args=(path,)) for _ in range(3)]
    for j in jobs:
        j.start()
    for j in jobs:
        j.join()
    entries, _ = TrialLog(path).read()
    assert len(entries) == 120 and len({e["pid"] for e in entries}) == 3


def test_numbers_that_are_not_numbers_stay_out(log):
    with pytest.raises(ValueError):
        log.append("backtest", result=float("nan"))
    assert len(log.read()[0]) == 5


def test_missing_file(tmp_path):
    assert TrialLog(tmp_path / "none").read() == ([], START)
    assert main(["verify", str(tmp_path / "none")]) == 1
