"""scripts/ab_clean_summary.py: window joins and the A/B verdict on synthetic runs."""
import csv
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import ab_clean_summary as ab  # noqa: E402

GAME = "Warhammer 40000 Space Marine 2 - Retail.exe"
ANCHOR_QPC = 5_000_000.0   # QPC ms at the anchor clock time
ANCHOR = "10:00:00.000"


def log_line(t, pairs, hz=40.0, pose=30.0):
    h, rem = divmod(t, 3600)
    m, s = divmod(rem, 60)
    return (f"[{int(h):02d}:{int(m):02d}:{s:06.3f}] [I] [tid:1] VrSession: status=OpenXR tracking active; session state=5; "
            f"queue=own epoch=6 submitted_pairs={pairs} per_eye_hz={hz} failed_transfers=0 last_render_id=1 "
            f"oldest_pose_age_ms={pose} submit_cpu_ms=0.8 stereo=true")


def clock(t):
    h, rem = divmod(t, 3600)
    m, s = divmod(rem, 60)
    return f"{int(h):02d}:{int(m):02d}:{s:06.3f}"


class Launch:
    """One game launch: a steady scene at `rate` pairs/s, `cpu_busy` ms per present, `cores` game cores."""

    def __init__(self, root: Path, name: str, arm: str, start: float, rate=50.0, cpu_busy=17.0, frame=18.0,
                 cores=5.0, other=5.0, windows=("walk", "vista", "walk"), state="completed"):
        self.dir = root / name
        self.dir.mkdir(parents=True)
        self.name, self.arm, self.start = name, arm, start
        seconds = 30 * len(windows) + 10
        offset = ANCHOR_QPC - ab.clock_seconds(ANCHOR) * 1000
        (self.dir / "sm2vr.log").write_text("\n".join(
            log_line(start + t, int(t * rate)) for t in range(0, seconds, 5)) + "\nnoise line\n", encoding="utf-8")
        with (self.dir / "presentmon.csv").open("w", newline="", encoding="utf-8") as f:
            w = csv.writer(f)
            w.writerow(["Application", "ProcessID", "CPUStartQPCTime", "FrameTime", "CPUBusy", "GPUBusy"])
            t = 0.0
            while t < seconds * 1000:
                w.writerow([GAME, 1, (start * 1000 + t) + offset, frame, cpu_busy, 15.0])
                w.writerow(["other.exe", 2, (start * 1000 + t) + offset, 1, 1, 1])
                t += frame
        with (self.dir / "gpu.csv").open("w", newline="", encoding="utf-8") as f:
            f.write("timestamp, utilization.gpu [%], clocks.current.graphics [MHz], power.draw [W]\n")
            for t in range(seconds):
                f.write(f"2026/12/20 {clock(start + t)}, 80, 2550, 280.0\n")
        with (self.dir / "cpu.csv").open("w", newline="", encoding="utf-8") as f:
            f.write("time,total_pct,game_cores,other_pct\n")
            for t in range(seconds):
                f.write(f"{clock(start + t)},{other + cores * 3},{cores},{other}\n")
        self.windows = []
        for i, scenario in enumerate(windows):
            a = start + 5 + 30 * i
            self.windows.append({"launch": name, "arm": arm, "label": f"{arm}_{scenario}_{i}", "scenario": scenario,
                                 "start_local": clock(a), "end_local": clock(a + 20), "driver_state": state,
                                 "mod_log": str(self.dir / "sm2vr.log"), "presentmon": str(self.dir / "presentmon.csv"),
                                 "gpu_csv": str(self.dir / "gpu.csv"), "cpu_csv": str(self.dir / "cpu.csv"),
                                 "anchor_qpc_ms": ANCHOR_QPC, "anchor_local": ANCHOR})


def write_run(root: Path, launches):
    rows = [w for launch in launches for w in launch.windows]
    with (root / "windows.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


class Summary(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())

    def tearDown(self):
        shutil.rmtree(self.root, ignore_errors=True)

    def run_ab(self, *launches):
        write_run(self.root, launches)
        return ab.summarise(self.root, "master")

    def test_window_metrics_join_log_presentmon_gpu_and_cpu(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000, rate=52, cpu_busy=17, cores=5.5, other=4))
        w = s["windows"][0]
        self.assertAlmostEqual(w["pairs_s"], 52, delta=0.5)
        self.assertAlmostEqual(w["cpu_busy_ms"], 17)
        self.assertAlmostEqual(w["frame_ms"], 18)
        self.assertAlmostEqual(w["fps"], 1000 / 18, delta=1.5)
        self.assertAlmostEqual(w["game_cores"], 5.5)
        self.assertAlmostEqual(w["other_pct"], 4)
        self.assertAlmostEqual(w["gpu_w"], 280)
        self.assertEqual(w["pose_age_ms"], 30)

    def test_interleaved_match(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000), Launch(self.root, "p1", "perf", 36200, cpu_busy=17.5),
                        Launch(self.root, "m2", "master", 36400, cpu_busy=16.8))
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "match")

    def test_regression_needs_every_launch_beyond_worst_baseline(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000), Launch(self.root, "p1", "perf", 36200, rate=30, cpu_busy=30, cores=8),
                        Launch(self.root, "m2", "master", 36400), Launch(self.root, "p2", "perf", 36600, rate=31, cpu_busy=29, cores=8))
        arm = s["verdict"]["arms"]["perf"]
        self.assertEqual(arm["verdict"], "regression")
        self.assertIn("cpu_busy_ms", arm["worse"])
        self.assertIn("pairs_s", arm["worse"])
        self.assertNotIn("game_cores", arm["worse"], "too noisy between identical launches to decide on")

    def test_one_slow_launch_of_two_is_not_a_regression(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000), Launch(self.root, "p1", "perf", 36200, cpu_busy=30),
                        Launch(self.root, "m2", "master", 36400), Launch(self.root, "p2", "perf", 36600))
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "match")

    def test_baseline_drift_or_contention_is_inconclusive(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000), Launch(self.root, "p1", "perf", 36200, cpu_busy=30),
                        Launch(self.root, "m2", "master", 36400, cpu_busy=24))
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "inconclusive")
        self.assertGreater(s["verdict"]["baseline_drift"]["cpu_busy_ms"], ab.BASELINE_DRIFT)
        (self.root / "c").mkdir()
        # Only other CPU above the baseline launches counts as contention.
        s = self.run_ab(Launch(self.root / "c", "m1", "master", 36000, other=20), Launch(self.root / "c", "p1", "perf", 36200, cpu_busy=30, other=27),
                        Launch(self.root / "c", "m2", "master", 36400, other=20))
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "inconclusive")
        self.assertEqual(s["verdict"]["contended_launches"], ["p1"])

    def test_uniform_vr_background_is_not_contention(self):
        # SteamVR and driver time keep other CPU near 20% in every VR launch.
        s = self.run_ab(Launch(self.root, "m1", "master", 36000, other=20), Launch(self.root, "p1", "perf", 36200, other=21),
                        Launch(self.root, "m2", "master", 36400, other=19))
        self.assertEqual(s["verdict"]["contended_launches"], [])
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "match")

    def test_contended_baseline_makes_every_arm_inconclusive(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000, other=10), Launch(self.root, "p1", "perf", 36200, other=10),
                        Launch(self.root, "m2", "master", 36400, other=10), Launch(self.root, "m3", "master", 36600, other=30))
        self.assertIn("m3", s["verdict"]["contended_launches"])
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "inconclusive")

    def test_single_baseline_launch_is_inconclusive(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000), Launch(self.root, "p1", "perf", 36200, cpu_busy=30))
        self.assertEqual(s["verdict"]["arms"]["perf"]["verdict"], "inconclusive")

    def test_failed_windows_are_left_out_of_the_launch_median(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000, state="clock_gap"))
        launch = s["launches"]["m1"]
        self.assertEqual(launch["completed"], 0)
        self.assertIsNone(launch["cpu_busy_ms"])

    def test_markdown_lists_each_launch_and_verdict(self):
        s = self.run_ab(Launch(self.root, "m1", "master", 36000), Launch(self.root, "p1", "perf", 36200),
                        Launch(self.root, "m2", "master", 36400))
        text = ab.markdown(s)
        self.assertIn("`m1`", text)
        self.assertIn("`perf` vs `master`: **match**", text)


class Parsing(unittest.TestCase):
    def test_log_line_parse_and_rate(self):
        samples = ab.parse_mod_log([log_line(100, 0), "junk", log_line(105, 250), log_line(110, 500)])
        self.assertEqual(len(samples), 3)
        rate, pose = ab.window_pairs(samples, 99, 111)
        self.assertAlmostEqual(rate, 50)
        self.assertEqual(ab.window_pairs(samples, 104, 106), (None, None))

    def test_percentile(self):
        self.assertEqual(ab.percentile([1, 2, 3, 4, 5], 0.5), 3)
        self.assertAlmostEqual(ab.percentile(list(range(101)), 0.95), 95)


if __name__ == "__main__":
    unittest.main()
