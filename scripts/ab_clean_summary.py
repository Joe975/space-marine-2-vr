"""Summarise a controlled, interleaved A/B of mod builds (scripts/ab-clean-runner.ps1).

Each arm is one game launch with one DLL; the runner records the measured windows in windows.csv
and, per arm, presentmon.csv / gpu.csv (perf-campaign-companion.ps1), cpu.csv (its own 1 Hz
process sampler) and the mod log. This joins them per window:

  pairs_s      fresh stereo pairs per second (VrSession submitted_pairs in the mod log)
  frame_ms     PresentMon FrameTime median, p95_frame_ms its 95th percentile
  cpu_busy_ms  PresentMon CPUBusy median (game CPU time per present), gpu_busy_ms GPUBusy median
  game_cores   the game process's CPU time per wall second (cores in use)
  other_pct    host CPU % used by everything except the game (contention check)
  gpu_util / gpu_w  nvidia-smi means

then compares each arm with the baseline arm. The verdict only calls a regression when the arm is
outside the baseline's own repeat spread by a margin, and calls the run inconclusive when the
baseline repeats disagree or the host was busy. docs/validation/avarax-cpu-ab-2026-12-20.md.

  python scripts/ab_clean_summary.py G:/work/sm2-vr/clean-ab-20261220/run [--baseline master]
"""
from __future__ import annotations

import argparse
import csv
import json
import re
import statistics
from pathlib import Path

LOG_LINE = re.compile(r"^\[(\d\d):(\d\d):(\d\d)\.(\d{3})\].*VrSession: status=.*?submitted_pairs=(\d+) per_eye_hz=([\d.]+)"
                      r".*?oldest_pose_age_ms=([\d.]+)")
TERMINAL_OK = {"completed"}

# Verdict thresholds. A metric regresses when it is worse than the worst baseline repeat by both a
# relative and an absolute margin, so run-to-run noise on one launch cannot produce a verdict.
REL_MARGIN = 0.10
# Game cores stay in the table but not in the verdict: two identical master launches on 20 Dec used
# 5.1 and 6.3 cores at the same frame rate.
ABS_MARGIN = {"cpu_busy_ms": 1.5, "frame_ms": 1.5, "pairs_s": 3.0}
LOWER_IS_BETTER = {"cpu_busy_ms": True, "frame_ms": True, "pairs_s": False}
BASELINE_DRIFT = 0.10      # baseline repeats further apart than this make the run inconclusive
# Contention: host CPU % outside the game this far above the baseline launches' median. Not an absolute
# limit: SteamVR and driver time keep it near 19-20% in every VR launch (11.5% with no game).
OTHER_CPU_EXCESS = 5.0


def clock_seconds(text: str) -> float:
    """'HH:MM:SS.fff' local clock time to seconds of the day."""
    h, m, s = text.strip().split(":")
    return int(h) * 3600 + int(m) * 60 + float(s)


def parse_mod_log(lines) -> list[tuple[float, int, float, float]]:
    """(seconds of day, submitted_pairs, per_eye_hz, oldest_pose_age_ms) per VrSession status line."""
    out = []
    for line in lines:
        m = LOG_LINE.match(line)
        if m:
            t = int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3]) + int(m[4]) / 1000
            out.append((t, int(m[5]), float(m[6]), float(m[7])))
    return out


def window_pairs(samples, start: float, end: float):
    """Pairs/s and median pose age between the first and last status line inside [start, end]."""
    inside = [s for s in samples if start <= s[0] <= end]
    if len(inside) < 2 or inside[-1][0] <= inside[0][0]:
        return None, None
    rate = (inside[-1][1] - inside[0][1]) / (inside[-1][0] - inside[0][0])
    return rate, statistics.median(s[3] for s in inside)


def percentile(values, q: float) -> float:
    ordered = sorted(values)
    if not ordered:
        raise ValueError("no values")
    k = (len(ordered) - 1) * q
    lo, hi = int(k), min(int(k) + 1, len(ordered) - 1)
    return ordered[lo] + (ordered[hi] - ordered[lo]) * (k - lo)


def parse_presentmon(path: Path, application: str = "Warhammer 40000 Space Marine 2 - Retail.exe"):
    """(qpc_ms, frame_ms, cpu_busy_ms, gpu_busy_ms) per present of the game's swap chain."""
    rows = []
    with path.open(encoding="utf-8-sig", newline="") as f:
        for r in csv.DictReader(f):
            if r.get("Application") != application:
                continue
            try:
                rows.append((float(r["CPUStartQPCTime"]), float(r["FrameTime"]), float(r["CPUBusy"]), float(r["GPUBusy"])))
            except (KeyError, ValueError):
                continue
    return rows


def window_present(rows, start_qpc: float, end_qpc: float):
    inside = [r for r in rows if start_qpc <= r[0] <= end_qpc]
    if len(inside) < 10:
        return {}
    return {"presents": len(inside),
            "fps": len(inside) / ((end_qpc - start_qpc) / 1000),
            "frame_ms": statistics.median(r[1] for r in inside),
            "p95_frame_ms": percentile([r[1] for r in inside], 0.95),
            "cpu_busy_ms": statistics.median(r[2] for r in inside),
            "gpu_busy_ms": statistics.median(r[3] for r in inside)}


def parse_timed_csv(path: Path):
    """Rows of a CSV whose first column is a local wall time 'YYYY/MM/DD HH:MM:SS.fff' or 'HH:MM:SS.fff'."""
    out = []
    with path.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.reader(f)
        header = [h.strip() for h in next(reader, [])]
        for row in reader:
            if not row:
                continue
            stamp = row[0].strip().split(" ")[-1]
            try:
                values = {h: float(v) for h, v in zip(header[1:], row[1:]) if v.strip() not in ("", "NA", "[N/A]")}
                out.append((clock_seconds(stamp), values))
            except ValueError:
                continue
    return out


def window_mean(rows, start: float, end: float, column: str):
    values = [v[column] for t, v in rows if start <= t <= end and column in v]
    return statistics.fmean(values) if values else None


def summarise_window(w: dict, log_samples, present_rows, gpu_rows, cpu_rows) -> dict:
    start, end = clock_seconds(w["start_local"]), clock_seconds(w["end_local"])
    out = {"arm": w["arm"], "label": w["label"], "scenario": w["scenario"], "state": w["driver_state"]}
    out["pairs_s"], out["pose_age_ms"] = window_pairs(log_samples, start, end)
    if present_rows and w.get("anchor_qpc_ms") and w.get("anchor_local"):
        offset = float(w["anchor_qpc_ms"]) - clock_seconds(w["anchor_local"]) * 1000
        out.update(window_present(present_rows, start * 1000 + offset, end * 1000 + offset))
    if gpu_rows:
        out["gpu_util"] = window_mean(gpu_rows, start, end, "utilization.gpu [%]")
        out["gpu_w"] = window_mean(gpu_rows, start, end, "power.draw [W]")
    if cpu_rows:
        out["game_cores"] = window_mean(cpu_rows, start, end, "game_cores")
        out["other_pct"] = window_mean(cpu_rows, start, end, "other_pct")
    return out


def arm_aggregate(windows: list[dict]) -> dict:
    """Median of each metric over an arm's completed windows."""
    ok = [w for w in windows if w["state"] in TERMINAL_OK]
    agg = {"windows": len(windows), "completed": len(ok)}
    for key in ("pairs_s", "frame_ms", "p95_frame_ms", "cpu_busy_ms", "gpu_busy_ms", "game_cores", "other_pct", "gpu_util", "gpu_w", "pose_age_ms"):
        values = [w[key] for w in ok if w.get(key) is not None]
        agg[key] = statistics.median(values) if values else None
    return agg


def worse(metric: str, value: float, reference: float) -> bool:
    margin = max(abs(reference) * REL_MARGIN, ABS_MARGIN[metric])
    return value > reference + margin if LOWER_IS_BETTER[metric] else value < reference - margin


def verdict(launches: dict[str, dict], arm_of: dict[str, str], baseline: str) -> dict:
    """Per arm: 'regression', 'match' or 'inconclusive', with the metrics that decided it.

    launches maps launch name (one game launch) -> aggregate; arm_of maps launch -> arm. The baseline
    arm should have two or more launches (interleaved); its spread is the noise reference."""
    base = [launches[k] for k, a in arm_of.items() if a == baseline]
    result = {"baseline": baseline, "baseline_launches": len(base), "arms": {}}
    base_other = [b["other_pct"] for b in base if b.get("other_pct") is not None]
    other_ref = statistics.median(base_other) if base_other else None
    result["other_pct_reference"] = other_ref
    contended = [k for k, v in launches.items()
                 if other_ref is not None and v.get("other_pct") is not None and v["other_pct"] > other_ref + OTHER_CPU_EXCESS]
    result["contended_launches"] = contended
    drift = {}
    for metric in ABS_MARGIN:
        values = [b[metric] for b in base if b.get(metric) is not None]
        if len(values) >= 2 and min(values) > 0:
            drift[metric] = (max(values) - min(values)) / min(values)
    result["baseline_drift"] = drift
    unstable = (len(base) < 2 or any(d > BASELINE_DRIFT for d in drift.values())
                or any(arm_of[k] == baseline for k in contended))
    for arm in sorted(set(arm_of.values()) - {baseline}):
        runs = [launches[k] for k, a in arm_of.items() if a == arm]
        arm_contended = any(arm_of[k] == arm for k in contended)
        reasons = []
        for metric in ABS_MARGIN:
            ref = [b[metric] for b in base if b.get(metric) is not None]
            vals = [r[metric] for r in runs if r.get(metric) is not None]
            if not ref or not vals:
                continue
            reference = max(ref) if LOWER_IS_BETTER[metric] else min(ref)  # worst baseline repeat
            if all(worse(metric, v, reference) for v in vals):
                reasons.append(metric)
        if unstable or arm_contended:
            state = "inconclusive"
        else:
            state = "regression" if reasons else "match"
        result["arms"][arm] = {"verdict": state, "worse": reasons, "launches": len(runs)}
    return result


def load_run(run_dir: Path):
    with (run_dir / "windows.csv").open(encoding="utf-8-sig", newline="") as f:
        rows = list(csv.DictReader(f))
    cache: dict[str, object] = {}

    def cached(path_text, loader):
        if not path_text:
            return None
        if path_text not in cache:
            path = Path(path_text)
            try:
                cache[path_text] = loader(path) if path.exists() else None
            except OSError:  # still open for writing (a launch in progress): summarise without it
                cache[path_text] = None
        return cache[path_text]

    windows = []
    for w in rows:
        log = cached(w.get("mod_log"), lambda p: parse_mod_log(p.read_text(encoding="utf-8", errors="replace").splitlines()))
        pm = cached(w.get("presentmon"), parse_presentmon)
        gpu = cached(w.get("gpu_csv"), parse_timed_csv)
        cpu = cached(w.get("cpu_csv"), parse_timed_csv)
        s = summarise_window(w, log or [], pm or [], gpu or [], cpu or [])
        s["launch"] = w["launch"]
        windows.append(s)
    return rows, windows


def summarise(run_dir: Path, baseline: str) -> dict:
    rows, windows = load_run(run_dir)
    arm_of = {r["launch"]: r["arm"] for r in rows}
    launches = {k: arm_aggregate([w for w in windows if w["launch"] == k]) for k in arm_of}
    return {"windows": windows, "launches": {k: {"arm": arm_of[k], **v} for k, v in launches.items()},
            "verdict": verdict(launches, arm_of, baseline)}


def fmt(v, digits=2):
    return "" if v is None else f"{v:.{digits}f}"


def markdown(summary: dict) -> str:
    out = ["| Launch | Arm | Done | Pairs/s | FrameMs | p95 | CPUBusy | GPUBusy | Game cores | Other CPU % | GPU % / W |",
           "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for k, v in summary["launches"].items():
        out.append(f"| `{k}` | {v['arm']} | {v['completed']}/{v['windows']} | {fmt(v['pairs_s'])} | {fmt(v['frame_ms'])} | "
                   f"{fmt(v['p95_frame_ms'])} | {fmt(v['cpu_busy_ms'])} | {fmt(v['gpu_busy_ms'])} | {fmt(v['game_cores'])} | "
                   f"{fmt(v['other_pct'], 1)} | {fmt(v['gpu_util'], 0)} / {fmt(v['gpu_w'], 0)} |")
    v = summary["verdict"]
    out.append("")
    for arm, r in v["arms"].items():
        out.append(f"- `{arm}` vs `{v['baseline']}`: **{r['verdict']}**" + (f" (worse: {', '.join(r['worse'])})" if r["worse"] else ""))
    if v["contended_launches"]:
        out.append(f"- Contended launches (other CPU over baseline {v['other_pct_reference']:.1f}% + {OTHER_CPU_EXCESS}): "
                   f"{', '.join(v['contended_launches'])}")
    out.append("- Baseline drift: " + ", ".join(f"{k} {d:.1%}" for k, d in v["baseline_drift"].items()))
    return "\n".join(out) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("run_dir", type=Path)
    parser.add_argument("--baseline", default="master")
    args = parser.parse_args()
    summary = summarise(args.run_dir, args.baseline)
    (args.run_dir / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    text = markdown(summary)
    (args.run_dir / "summary.md").write_text(text, encoding="utf-8")
    print(text)


if __name__ == "__main__":
    main()
