"""publish-release.ps1 refuses a commit without a passing hangar perf check (docs/RELEASING.md)."""
import json
import tempfile
import unittest
from pathlib import Path

from installer_support import FIXTURES, REPO, TEMP, run_ps_json

COMMIT = 'a' * 40


class HangarPerfGateTests(unittest.TestCase):
    def problems(self, folder):
        return run_ps_json(FIXTURES / 'hangar_gate.ps1', folder, COMMIT)

    def write(self, folder, **result):
        (Path(folder) / f'hangar-check-{COMMIT}.json').write_text(json.dumps(result), encoding='utf-8')

    def test_only_a_passing_check_on_this_commit_opens_the_gate(self):
        TEMP.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            self.assertIn('No hangar perf check', self.problems(work)[0])
            self.write(work, commit=COMMIT, **{'pass': False})
            self.assertIn('failed', self.problems(work)[0])
            self.write(work, commit='b' * 40, **{'pass': True})
            self.assertIn('names commit', self.problems(work)[0])
            self.write(work, commit=COMMIT, **{'pass': True})
            self.assertEqual(self.problems(work), [])

    def test_publish_runs_the_gate(self):
        text = (REPO / 'scripts' / 'publish-release.ps1').read_text(encoding='utf-8')
        self.assertIn("release-gates.ps1", text)
        self.assertIn('Test-Sm2HangarPerf', text)


if __name__ == '__main__':
    unittest.main()
