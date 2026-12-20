"""The perf controls in Sm2Probe.cpp (VideoQuality, FoveatedVrs, HiddenAreaMask, NativeMemory)
are opt-in. They must find their live file only through their own variable (opt_in_control::path),
never control_path(): its fallback beside shading.txt is set up in every dev and player launch,
so it configured them in every run.
tests/test_opt_in_control.cpp covers the helper; this covers the wiring, which needs the whole mod."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[1] / "mod/src/Sm2Probe.cpp").read_text(encoding="utf-8")
OPT_IN = ["SM2VR_VIDEO_QUALITY_CONTROL", "SM2VR_FOVEATED_VRS_CONTROL", "SM2VR_HIDDEN_AREA_MASK_CONTROL",
          "SM2VR_NATIVE_MEMORY_CONTROL"]


class OptInWiring(unittest.TestCase):
    def test_opt_in_controls_skip_the_shading_fallback(self):
        for variable in OPT_IN:
            with self.subTest(variable):
                self.assertIn(f'opt_in_control::path(L"{variable}")', SOURCE)
                self.assertNotRegex(SOURCE, rf'control_path\(L"{variable}"')


if __name__ == "__main__":
    unittest.main()
