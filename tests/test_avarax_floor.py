from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from avarax_floor import changed_fraction, flashes  # noqa: E402


class FloorTests(unittest.TestCase):
    def test_light_and_dark_pulses_with_one_eye_repeated(self):
        for base, pulse in [(0, 255), (255, 0)]:
            a = np.full((30, 40), base, np.uint8)
            b = a.copy()
            b[2:22, 3:23] = pulse
            samples = [(0, a), (.02, b), (.03, b), (.05, a)]
            self.assertEqual(list(flashes(samples)), [(1, 400)])

    def test_moving_line_and_small_noise_are_not_flashes(self):
        frames = np.zeros((3, 32, 32), np.uint8)
        for i, x in enumerate((10, 15, 11)):
            frames[i, :, x] = 255
        frames[1, :, :4] = 9
        self.assertEqual(list(flashes(zip([0, .02, .04], frames))), [(1, 0)])

    def test_missing_static_stripe_is_quiet_but_changes_the_view(self):
        bare = np.zeros((20, 40, 3), np.uint8)
        painted = bare.copy()
        painted[:, :10] = 255
        self.assertEqual(list(flashes(zip([0, .02, .04], [bare[..., 0]] * 3))), [])
        self.assertEqual(changed_fraction(painted, bare), .25)
        self.assertEqual(changed_fraction(bare, painted), .25)
        self.assertEqual(changed_fraction(bare, bare + 8), 0)

    def test_exclude_long_gaps_and_clock_wrap(self):
        a = np.zeros((10, 10), np.uint8)
        for end in (.09, -1):
            self.assertEqual(list(flashes([(0, a), (.02, a+40), (end, a)])), [])
