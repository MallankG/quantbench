"""Writes results/*.json in the format of docs/CONTRACTS.md, section 6."""
import datetime
import json
import pathlib
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
MACHINE = "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux"


def commit() -> str:
    return subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=ROOT, check=True,
                          capture_output=True, text=True).stdout.strip()


def number(value: float, error: float | None = None, note: str = "") -> dict:
    return {"value": round(float(value), 4), "error": None if error is None else round(float(error), 4), "note": note}


def published(value: float, source: str, url: str, error: float | None = None) -> dict:
    return {"value": value, "error": error, "source": source, "url": url}


def result(suite: str, id: str, name: str, metric: str, unit: str, *, data: str, settings: str, better: str = "higher",
           published: dict | None = None, reproduced: dict | None = None, own: dict | None = None,
           allowed: float | None = None, why: str = "") -> dict:
    """One score. `allowed` is how far from the published number still counts as done."""
    ours = reproduced or own
    status = "not_run" if ours is None else "done"
    if ours and published and allowed is not None:
        gap = ours["value"] - published["value"]
        if (better == "match" and abs(gap) > allowed) or (better == "higher" and gap < -allowed):
            status = "missed"
            # "27 percent below" would mean a share of the published number.
            why = f"{abs(gap):.1f} {'points' if unit == 'percent' else unit} {'below' if gap < 0 else 'above'} the published number; allowed was {allowed:g}. {why}".strip()
    run = None if ours is None else {"machine": MACHINE, "data": data, "code": commit(), "settings": settings,
                                     "date": datetime.date.today().isoformat()}
    return {"id": id, "suite": suite, "name": name, "metric": metric, "unit": unit, "better": better,
            "published": published, "reproduced": reproduced, "own": own, "status": status, "why": why, "run": run}


def write(name: str, content: object) -> None:
    path = ROOT / "results" / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(content, indent=1, ensure_ascii=False) + "\n")
    print(f"wrote {path.relative_to(ROOT)}")
