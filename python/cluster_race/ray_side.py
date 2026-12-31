"""The same jobs with Ray (https://ray.io), in the two ways a Ray user would write it.

    tasks    one task for each job. Ray decides where it runs. The least code.
    actors   one actor for each CPU, and a loop here that gives each actor jobs for the stock
             and day it has. More code, less moving of data.

Both run our own C++ backtest (`qb_job`), so only the sharing out differs. The files travel
through Ray's object store, which keeps one copy on each machine that needs it.

Reads the jobs from `qb_job --jobs`, one per line, and prints the seconds and the answers.
"""
import collections
import json
import os
import pathlib
import subprocess
import sys
import time

import ray



class Program:
    """`qb_job` stays open and keeps the latest stock and day in memory."""

    def __init__(self, program: str):
        self.folder = pathlib.Path("/mnt")  # each machine of the race has its own
        self.child = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def run(self, name: str, data: bytes, request: dict) -> str:
        file = self.folder / name
        if not file.exists():
            part = file.with_suffix(f".{os.getpid()}")
            part.write_bytes(data)
            part.rename(file)
        self.child.stdin.write(json.dumps([str(file), request]) + "\n")
        self.child.stdin.flush()
        return self.child.stdout.readline()


_program = None


@ray.remote(num_cpus=1)
def task(program: str, name: str, data: bytes, request: dict) -> str:
    global _program  # Ray uses the same process for many tasks
    _program = _program or Program(program)
    return _program.run(name, data, request)


@ray.remote(num_cpus=1)
class Runner:
    def __init__(self, program: str):
        self.program = Program(program)

    def run(self, name: str, data: bytes, request: dict) -> str:
        return self.program.run(name, data, request)


def with_tasks(program: str, jobs: list, data: dict) -> dict:
    calls = {task.remote(program, name, data[name], request): key for name, request, key, _ in jobs}
    return dict(zip(calls.values(), ray.get(list(calls))))


def with_actors(program: str, jobs: list, data: dict, runners: list, ahead: int) -> dict:
    """`ahead`: calls that an actor has at any time, so that it never waits for the network."""
    groups, weight = collections.defaultdict(collections.deque), {}
    for name, request, key, events in jobs:
        groups[name].append((request, key))
        weight[name] = events
    on, calls, answers = {r: None for r in runners}, {}, {}

    def give(runner) -> None:
        if not groups:
            return
        if on[runner] not in groups:  # the most work left for each runner on it
            on[runner] = max(groups, key=lambda g: weight[g] * len(groups[g]) / (1 + list(on.values()).count(g)))
        name = on[runner]
        request, key = groups[name].popleft()
        if not groups[name]:
            del groups[name]
        calls[runner.run.remote(name, data[name], request)] = (runner, key)

    for _ in range(ahead):
        for r in runners:
            give(r)
    while calls:
        for done in ray.wait(list(calls), num_returns=1)[0]:
            runner, key = calls.pop(done)
            answers[key] = ray.get(done)
            give(runner)
    return answers


def main() -> None:
    way, program, lines, cpus, ahead = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
    ray.init(address="auto", log_to_driver=False, logging_level="ERROR")
    runners = []
    if way == "actors":  # they start before the clock does, like Ray itself
        runners = [Runner.remote(program) for _ in range(cpus)]
        ray.get([r.__ray_ready__.remote() for r in runners])
    start = time.perf_counter()
    jobs, data = [], {}
    for path, request, key, events in map(json.loads, lines.read_text().splitlines()):
        name = "-".join(pathlib.Path(path).parts[-3:])  # day-stock-events.qbt
        if name not in data:
            data[name] = ray.put(pathlib.Path(path).read_bytes())
        jobs.append((name, request, key, events))
    answers = with_actors(program, jobs, data, runners, ahead) if way == "actors" else with_tasks(program, jobs, data)
    seconds = time.perf_counter() - start
    json.dump({"seconds": seconds, "answers": {k: json.loads(v) for k, v in answers.items()}}, sys.stdout)


if __name__ == "__main__":
    main()
