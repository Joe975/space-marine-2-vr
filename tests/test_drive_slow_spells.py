import importlib.util
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "drive_slow_spells", Path(__file__).resolve().parents[1] / "scripts" / "drive-slow-spells.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class SpellsTests(unittest.TestCase):
    def test_groups_slow_reads_and_splits_on_a_gap(self):
        reads = [(0.0, 0.5), (1.0, 33.0), (1.1, 33.0), (1.2, 0.5), (5.0, 33.0), (6.0, 0.5)]
        self.assertEqual(module.spells(reads), [[1.0, 1.1, 2], [5.0, 5.0, 1]])

    def test_fast_reads_make_no_spell(self):
        self.assertEqual(module.spells([(0.0, 0.5), (0.1, 14.9)]), [])


if __name__ == "__main__":
    unittest.main()
