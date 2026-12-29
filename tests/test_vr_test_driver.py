import importlib.util
import json
import math
from pathlib import Path
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("driver", ROOT / "scripts/vr_test_driver.py")
driver = importlib.util.module_from_spec(spec)
spec.loader.exec_module(driver)


class DriverTests(unittest.TestCase):
    def test_perf_routes_balance_inputs_and_finish_neutral(self):
        for name in ('perf_walk_turn', 'perf_advance'):
            script = json.loads((ROOT / 'config/test_driver' / f'{name}.json').read_text())
            self.assertEqual(script['mode'], 'scripted_head')
            frames = script['frames']
            self.assertEqual(frames[-1]['ms'], script['duration_ms'])
            self.assertEqual(frames[-1]['head'], frames[0]['head'])
            self.assertFalse(set(frames[-1]) - {'ms', 'head', 'buttons'})
            self.assertFalse(frames[-1].get('buttons'))
            spans = [(a, b['ms'] - a['ms']) for a, b in zip(frames, frames[1:])]
            if name == 'perf_walk_turn':
                # Keep the same starting view for repeats. Collision can still cause drift.
                for axis in (0, 1):
                    inputs = [a.get('move', [0, 0])[axis] * ms for a, ms in spans]
                    self.assertGreater(max(inputs), 0)
                    self.assertEqual(sum(inputs), 0)
                self.assertTrue({-60, 60} <= {a['head'][3] for a in frames})
            else:
                self.assertEqual(sum(a.get('turn', 0) * ms for a, ms in spans), 0)
                self.assertEqual([key for a in frames for key in a['buttons']],
                                 ['sprint', 'dodge', 'dodge', 'sprint', 'dodge'])

    def test_grenade_head_looks_keep_physical_belt_fixed_and_cancel_slowly(self):
        script = json.loads((ROOT / 'config/test_driver/grenade_belt_head_looks.json').read_text())
        self.assertEqual(script['mode'], 'scripted_head')
        self.assertEqual(script['duration_ms'], 24000)
        for phase, yaw in enumerate([0, 90, 180, -90]):
            rows = script['frames'][phase * 12:(phase + 1) * 12]
            self.assertEqual(rows[1]['left_grip'], 1)
            self.assertNotIn('left_grip', rows[5])
            self.assertEqual(rows[7]['left_grip'], 1)
            self.assertNotIn('left_grip', rows[10])
            for row in rows:
                self.assertEqual(row['head'][3], yaw)
                self.assertFalse(set(row) - {'ms', 'head', 'left', 'right', 'left_grip'})
            # Driver hands are relative to the yaw-only head: compensate them so
            # only the gaze changes while each acquisition point stays by the waist.
            x, y, z = rows[1]['left'][:3]
            r = math.radians(yaw)
            self.assertAlmostEqual(x * math.cos(r) + z * math.sin(r), -.1, places=5)
            self.assertAlmostEqual(-x * math.sin(r) + z * math.cos(r), .025, places=5)
            self.assertEqual(y, -.65)
            self.assertGreater(rows[3]['ms'] - rows[2]['ms'], 800)

    def test_hand_visibility_sweep_keeps_pose_and_rotates_without_locomotion(self):
        script=json.loads((ROOT/'config/test_driver/hands_50cm_rotation.json').read_text())
        self.assertEqual(script['mode'],'scripted_head')
        self.assertEqual(script['duration_ms'],120000)
        self.assertEqual([f['head'][3] for f in script['frames'][::2]],[0,45,90,135,180,-135,-90,-45,0])
        for f in script['frames']:
            self.assertEqual(f['left'],[-.18,-.1,-.5,0,0,0])
            self.assertEqual(f['right'],[.18,-.1,-.5,0,0,0])
            self.assertEqual(f['head'][:3],[0,0,0])
            self.assertFalse(set(f)-{'ms','head','left','right'})

    def test_view_displacement_uses_camera_handedness_not_rolling_actor(self):
        a = {"character": {"root": [0, 0, 0], "units_per_metre": .5},
             "camera": {"age_ms": 0, "anchored": True, "body_yaw": 180}}
        b = {"character": {"root": [2, 0, 0]}}
        self.assertAlmostEqual(driver.view_displacement(a, b)["right_metres"], 4)
        self.assertAlmostEqual(driver.view_displacement(a, b)["forward_metres"], 0)
        a["camera"]["body_yaw"] = 90
        self.assertAlmostEqual(driver.view_displacement(a, b)["forward_metres"], 4)
        a["camera"]["anchored"] = False
        self.assertIsNone(driver.view_displacement(a, b))

    def test_production_scenarios_compile_and_release_omitted_actions(self):
        for path in (ROOT / "config/test_driver").glob("*.json"):
            text = driver.compile_script(json.loads(path.read_text()), "scenario")
            self.assertTrue(text.startswith("SM2VR_TEST 1 scenario "))
            for row in text.splitlines()[1:]:
                self.assertEqual(len(row.split()), 30)
        text = driver.compile_script({"duration_ms": 500, "frames": [{"ms": 0, "buttons": ["dodge"]}, {"ms": 200}]}, "release")
        self.assertEqual(text.splitlines()[1].split()[1], "1")
        self.assertEqual(text.splitlines()[2].split()[1], "0")

    def test_the_turning_stick_can_be_pushed_up_and_down(self):
        # The alternative control scheme sprints and dodges on it (docs/ALTERNATIVE_CONTROLS.md).
        text = driver.compile_script({"duration_ms": 500, "frames": [{"ms": 0, "buttons": ["stick_up"]}, {"ms": 200, "buttons": ["stick_down", "sprint"]}]}, "stick")
        self.assertEqual([row.split()[1] for row in text.splitlines()[1:]], ["256", "516"])
        header = (ROOT / "mod/src/VrTestDriver.h").read_text(encoding="utf-8")
        self.assertIn(f"f.buttons>{sum(driver.BUTTONS.values())}", header, "the DLL takes every button the script can send")
        for name, use in (("stick_up", "f.buttons&256?1.f"), ("stick_down", "f.buttons&512?1.f")):
            self.assertIn(use, header, name)

    def test_invalid_inputs_never_replace_mailbox(self):
        cases = [{"duration_ms": 120001, "frames": [{"ms": 0}]},
                 {"duration_ms": 100, "frames": [{"ms": 0, "head": [1, 0, 0, 0, 0, 0]}]},
                 {"duration_ms": 100, "frames": [{"ms": 0, "move": [float("nan"), 0]}]},
                 {"duration_ms": 100, "frames": [{"ms": 0, "buttons": ["typo"]}]},
                 {"duration_ms": 100, "frames": [{"ms": 0}, {"ms": 0}]},
                 {"duration_ms": 100, "frames": [{"ms": 0, "left": [3, 0, 0, 0, 0, 0]}]}]
        for script in cases:
            with self.subTest(script=script), self.assertRaises(ValueError):
                driver.compile_script(script, "bad")

    def test_atomic_request_replaces_previous_request(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            driver.write_request(directory, "STOP one\n")
            driver.write_request(directory, "STOP two\n")
            self.assertEqual((directory / "request.txt").read_text(), "STOP two\n")
            self.assertEqual([p.name for p in directory.iterdir()], ["request.txt"])

    def test_request_waits_while_the_game_reads_the_old_one(self):
        real, refusals = driver.os.replace, [PermissionError(5, "in use")] * 2
        def busy(source, target):
            if refusals:
                raise refusals.pop()
            real(source, target)
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(driver.os, "replace", busy):
            driver.write_request(Path(folder), "next")
            self.assertEqual((Path(folder) / "request.txt").read_text(), "next")
            self.assertEqual(len(list(Path(folder).iterdir())), 1)

    def test_report_measures_native_outcome_instead_of_requested_direction(self):
        records = [{"type": "event", "event": "test_driver", "t": 1, "detail": "abc running "}]
        for t, root in ((1, [0, 0, 0]), (3, [0, 0, 2])):
            records.append({"type": "sample", "t": t, "character": {"age_ms": 0, "actor": "one", "root": root,
                            "root_z_axis": [0, 0, 1], "units_per_metre": 1}, "metrics": {"head_offset_metres": [0, 0, -.3]}})
        records.append({"type": "event", "event": "button", "t": 1.1, "name": "A_dodge_confirm", "down": True})
        records.append({"type": "event", "event": "test_driver", "t": 4, "detail": "abc completed "})
        result = driver.report_trace([json.dumps(r) for r in records], "abc")
        self.assertEqual(result['terminal'], 'completed')
        self.assertEqual(result['root_displacement_initial_body_axes']['forward_metres'], 2)
        self.assertEqual(result['root_displacement_initial_body_axes']['right_metres'], 0)
        self.assertEqual(len(result['dodge_windows']), 1)
        self.assertEqual(result['dodge_windows'][0]['actual']['forward_metres'], 2)


if __name__ == "__main__":
    unittest.main()
