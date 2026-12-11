"""The pre-release hangar perf check scores one launch's route steps against the baseline floors."""
import contextlib
import io
import json
import shutil
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import hangar_perf_check as module  # noqa: E402

TEMP = ROOT / "build" / "test_temp" / "hangar_perf_check"
BASELINE = {"steps": {"still": {"min_pairs_per_second": 40}, "rotate": {"min_pairs_per_second": 35}}}


def status(time, rate):
    return (f"[{time}.000] [I] [tid:1] VrSession: status=OpenXR tracking active; session state=5; epoch=1 "
            f"submitted_pairs=100 per_eye_hz={rate} failed_transfers=0 last_render_id=1 oldest_pose_age_ms=80 submit_cpu_ms=0.9")


class HangarPerfCheckTest(unittest.TestCase):
    def setUp(self):
        shutil.rmtree(TEMP, ignore_errors=True)
        (TEMP / "run").mkdir(parents=True)
        self.write_log([("10:00:05", 45), ("10:00:10", 47), ("10:00:15", 46), ("10:00:25", 38), ("10:00:30", 36)])
        (TEMP / "runs.csv").write_text(f"1A,{TEMP / 'run'}\n")
        (TEMP / "segments.csv").write_text("name,step,start,end,state\n"
                                           "1A,1still,10:00:00,10:00:20,completed\n1A,2rotate,10:00:21,10:00:35,completed\n")

    def write_log(self, samples):
        (TEMP / "run" / "sm2vr.log").write_text("\n".join(status(t, r) for t, r in samples) + "\n")

    def run_main(self, *extra):
        out = io.StringIO()
        baseline = TEMP / "baseline.json"
        baseline.write_text(json.dumps(BASELINE))
        with contextlib.redirect_stdout(out):
            code = module.main([str(TEMP), "--name", "1A", "--baseline", str(baseline), *extra])
        return code, out.getvalue()

    def test_a_launch_at_the_baseline_passes_and_records_its_commit(self):
        code, text = self.run_main("--commit", "abc123", "--out", str(TEMP / "result.json"))
        self.assertEqual(code, 0, text)
        result = json.loads((TEMP / "result.json").read_text())
        self.assertEqual((result["commit"], result["pass"]), ("abc123", True))
        self.assertEqual(result["steps"]["still"]["pairs_per_second"], 46)
        self.assertEqual(result["steps"]["rotate"]["pairs_per_second"], 37)

    def test_a_slow_step_fails_the_check(self):
        # 11 Dec 2026: a play run fell to 13-19 pairs/s in the hangar against ~45 in scripted runs.
        self.write_log([("10:00:05", 18), ("10:00:10", 16), ("10:00:15", 19), ("10:00:25", 38), ("10:00:30", 36)])
        code, text = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn("FAIL  still: 18.0", text)

    def test_a_step_with_no_stereo_fails_rather_than_passing_empty(self):
        self.write_log([("10:00:05", 45), ("10:00:10", 47)])
        code, text = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn("FAIL  rotate: -", text)

    def test_no_stereo_at_all_points_at_a_sleeping_headset(self):
        self.write_log([("10:00:05", 0), ("10:00:25", 0)])
        code, text = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn("was the headset asleep", text)

    def test_unknown_launch_or_relative_route_is_bad_input(self):
        baseline = TEMP / "baseline.json"
        baseline.write_text(json.dumps(BASELINE))
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(module.main([str(TEMP), "--name", "9Z", "--baseline", str(baseline)]), 2)
            self.assertEqual(module.main(["relative", "--name", "1A", "--baseline", str(baseline)]), 2)

    def test_the_shipped_baseline_covers_still_and_rotate(self):
        shipped = json.loads((ROOT / "config" / "hangar_perf_baseline.json").read_text(encoding="utf-8"))
        self.assertEqual(set(shipped["steps"]), {"still", "rotate"})
        for rule in shipped["steps"].values():
            self.assertGreater(rule["min_pairs_per_second"], 0)


if __name__ == "__main__":
    unittest.main()
