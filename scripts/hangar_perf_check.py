"""Pre-release hangar performance check: score one launch's hangar route against the baseline.

Usage: hangar_perf_check.py <abs route dir> --name 1A [--baseline config/hangar_perf_baseline.json]
                            [--commit <sha>] [--out <result.json>]

The route dir is what scripts/hangar-perf-check.ps1 (via hangar-route.ps1) writes: segments.csv and
runs.csv. For every step the baseline names, the median stereo pairs/s of that launch's VrSession
status lines inside the step's window must reach the step's floor. Exit 0 pass, 1 fail, 2 bad input.
The result JSON records the commit, so publish-release.ps1 can refuse a release whose commit has
no passing check (docs/RELEASING.md).
"""
from __future__ import annotations

import argparse
import csv
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import summarize_session_rate  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
BASELINE = ROOT / "config" / "hangar_perf_baseline.json"


def step_kind(step: str) -> str:
    return re.sub(r"^\d+", "", step)


def score(route: Path, name: str, baseline: dict) -> dict:
    """Median pairs/s per baseline step for launch `name`, with a verdict per step and overall."""
    runs = {row[0]: Path(row[1]) for row in csv.reader((route / "runs.csv").read_text().splitlines()) if row}
    if name not in runs:
        raise ValueError(f"launch {name} is not in runs.csv")
    lines = (runs[name] / "sm2vr.log").read_text(encoding="utf-8", errors="replace").splitlines()
    measured: dict[str, list[float]] = {}
    for seg in csv.DictReader((route / "segments.csv").read_text().splitlines()):
        if seg["name"] != name:
            continue
        rate = summarize_session_rate.summarize(lines, seg["start"], seg["end"])
        median = rate.get("pairs_per_second", {}).get("median")
        if median is not None:
            measured.setdefault(step_kind(seg["step"]), []).append(median)
    steps = {}
    for kind, rule in baseline["steps"].items():
        values = measured.get(kind, [])
        value = min(values) if values else None  # a step repeated must pass every time
        steps[kind] = {"pairs_per_second": value, "floor": rule["min_pairs_per_second"],
                       "pass": value is not None and value >= rule["min_pairs_per_second"]}
    return {"launch": name, "run": str(runs[name]), "steps": steps, "pass": all(s["pass"] for s in steps.values())}


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("route", type=Path)
    p.add_argument("--name", required=True)
    p.add_argument("--baseline", type=Path, default=BASELINE)
    p.add_argument("--commit", default="")
    p.add_argument("--out", type=Path)
    a = p.parse_args(argv)
    if not a.route.is_absolute() or not (a.route / "segments.csv").is_file() or not (a.route / "runs.csv").is_file():
        print("route must be an absolute folder holding segments.csv and runs.csv", file=sys.stderr)
        return 2
    baseline = json.loads(a.baseline.read_text(encoding="utf-8"))
    try:
        result = score(a.route, a.name, baseline)
    except (ValueError, OSError) as error:
        print(error, file=sys.stderr)
        return 2
    result.update(commit=a.commit, baseline=baseline)
    for kind, s in result["steps"].items():
        shown = "-" if s["pairs_per_second"] is None else f"{s['pairs_per_second']:.1f}"
        print(f"{'PASS' if s['pass'] else 'FAIL'}  {kind}: {shown} pairs/s (floor {s['floor']})")
    if all(s["pairs_per_second"] is None for s in result["steps"].values()):
        # 11 Dec 17:50: the Index slept (proximity sensor uncovered), so the session never left state 3.
        print("no stereo in any step: was the headset asleep? Cover the proximity sensor (docs/GAME_AUTOMATION.md) and rerun.")
    print("hangar perf:", "PASS" if result["pass"] else "FAIL")
    if a.out:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        a.out.write_text(json.dumps(result, indent=2), encoding="utf-8")
    return 0 if result["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
