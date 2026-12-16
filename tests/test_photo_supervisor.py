import ctypes
from ctypes import wintypes as w
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('photo_supervisor', ROOT/'scripts'/'supervise-photo-test.py')
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)

@unittest.skipUnless(os.name == 'nt', 'Windows process handles')
class SupervisorTests(unittest.TestCase):
    def receipt(self, p):
        k = ctypes.WinDLL('kernel32', use_last_error=True)
        k.GetProcessTimes.argtypes = [w.HANDLE] + [ctypes.POINTER(w.FILETIME)] * 4
        times = [w.FILETIME() for _ in range(4)]
        self.assertTrue(k.GetProcessTimes(w.HANDLE(int(p._handle)), *[ctypes.byref(t) for t in times]))
        return {'pid': p.pid, 'created_filetime': (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime,
                'executable': sys.executable}
    def test_retained_exit_and_identity_rejection(self):
        p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(2); raise SystemExit(9)'], creationflags=subprocess.CREATE_NO_WINDOW)
        receipt = self.receipt(p)
        for bad in [dict(receipt, created_filetime=receipt['created_filetime'] + 1), dict(receipt, executable='wrong.exe')]:
            with self.assertRaises(ValueError):
                m.RetainedProcess(bad)
        handle = m.RetainedProcess(receipt)
        try:
            self.assertIsNone(handle.poll())
            p.wait(timeout=10)
            self.assertEqual(handle.poll(), 9)
        finally:
            handle.close()
    def test_probe_supervision(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(m, 'ROOT', Path(tmp)):
            folder = m.prepare(10, True)
            config = json.loads((folder/'request.json').read_text())
            config['argv'] = [sys.executable, '-c', 'print("captured"); raise SystemExit(6)']
            m.write(folder/'request.json', config)
            m.supervise(folder)
            state = json.loads((folder/'status.json').read_text())
            self.assertEqual(state['launcher_exit'], 6)
            self.assertEqual(state['game'], 'not_observed')
            self.assertIn('captured', (folder/'launcher.stdout.log').read_text())
            self.assertIn('finished_utc', state)
    def test_command_has_no_scripted_controls_and_records_breadcrumb(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(m, 'ROOT', Path(tmp)), patch.object(m.shutil, 'which', return_value='pwsh.exe'):
            folder = m.prepare(3600)
            argv = json.loads((folder/'request.json').read_text())['argv']
            self.assertIn('-PoseEditor', argv)
            self.assertNotIn('-TestDriver', argv)
            self.assertNotIn('-ScriptedHead', argv)
            self.assertNotIn('-AutoContinue', argv)
            self.assertIn('-EnvSet', argv)
            self.assertIn('SM2VR_POSE_EDITOR_BREADCRUMBS=', argv[-1])
            self.assertNotIn('-StickPitch', argv)
            self.assertNotIn('-SharedShadows', argv)
            self.assertNotIn('-HzbControl', argv)
            self.assertNotIn('-EarlyOpenXrHandoff', argv)
            self.assertNotIn('-EyeSnapshots', argv)
            self.assertNotIn('SM2VR_DIAG_GUNSTRIKE_AB', argv[-1])
            combined = m.prepare(3600, gunstrike_ab=True)
            combined_argv = json.loads((combined/'request.json').read_text())['argv']
            self.assertIn('-PoseEditor', combined_argv)
            self.assertIn('-EyeSnapshots', combined_argv)
            self.assertEqual(combined_argv[-1].split(',')[-1], 'SM2VR_DIAG_GUNSTRIKE_AB=1')
    def test_look_perf_with_physical_controllers(self):
        shell = m.shutil.which('pwsh.exe')
        if not shell:
            self.skipTest('PowerShell 7 is unavailable')
        with tempfile.TemporaryDirectory(prefix='posing test ') as tmp, patch.object(m, 'ROOT', Path(tmp)):
            folder = m.prepare(3600, look_perf=True, pwsh=Path(shell))
            argv = json.loads((folder/'request.json').read_text())['argv']
            for flag in ('-TestDriver', '-ScriptedHead', '-AutoContinue'):
                self.assertNotIn(flag, argv)
            argv[4] = str(ROOT/'scripts'/'run-ordinary-headset.ps1')
            result = subprocess.run([*argv, '-PrintEnv'], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            env = json.loads(result.stdout)
            for key in ('SM2VR_POSE_EDITOR', 'SM2VR_STICK_PITCH', 'SM2VR_SMOOTH_TURN'):
                self.assertEqual(env[key], '1', key)
            self.assertEqual(Path(env['SM2VR_DIAG_SHADOW_REFRESH_CONTROL']).read_text().strip(), 'shared')
            self.assertEqual(Path(env['SM2VR_HZB_CONTROL']).read_text().strip(), 'shared_stable')
            self.assertEqual(Path(env['SM2VR_ORDINARY_HANDOFF_CONTROL']).read_text().strip(), 'xr_ready')
            self.assertEqual(env['SM2VR_POSE_EDITOR_BREADCRUMBS'], str(folder/'pose-breadcrumbs.log'))

    def test_combined_gunstrike_options_through_launcher(self):
        shell = m.shutil.which('pwsh.exe')
        if not shell:
            self.skipTest('PowerShell 7 is unavailable')
        with tempfile.TemporaryDirectory(prefix='combined test ') as tmp, patch.object(m, 'ROOT', Path(tmp)):
            folder = m.prepare(3600, gunstrike_ab=True, pwsh=Path(shell))
            argv = json.loads((folder/'request.json').read_text())['argv']
            argv[4] = str(ROOT/'scripts'/'run-ordinary-headset.ps1')
            result = subprocess.run([*argv, '-PrintEnv'], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            env = json.loads(result.stdout)
            self.assertEqual(env['SM2VR_POSE_EDITOR'], '1')
            self.assertEqual(env['SM2VR_NATIVE_HUD'], '1')
            self.assertEqual(env['SM2VR_DIAG_GUNSTRIKE_AB'], '1')
            self.assertEqual(env['SM2VR_EYE_DUMP_DIR'], env['SM2VR_ORDINARY_DUMP_DIR'])
            self.assertEqual(env['SM2VR_POSE_EDITOR_BREADCRUMBS'], str(folder/'pose-breadcrumbs.log'))
    def test_actual_printenv_with_spaced_breadcrumb(self):
        with tempfile.TemporaryDirectory(prefix='photo spaced ') as tmp:
            breadcrumb = str(Path(tmp)/'pose-breadcrumbs.log')
            shell = m.shutil.which('pwsh.exe')
            if not shell:
                self.skipTest('PowerShell 7 is unavailable')
            result = subprocess.run([shell, '-NoProfile', '-NonInteractive', '-File',
                str(ROOT/'scripts'/'run-ordinary-headset.ps1'), '-Controls', '-Gestures',
                '-PoseEditor', '-Trace', '-EnvSet', 'SM2VR_POSE_EDITOR_BREADCRUMBS=' + breadcrumb,
                '-PrintEnv'], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            env = json.loads(result.stdout)
            self.assertEqual(env['SM2VR_POSE_EDITOR_BREADCRUMBS'], breadcrumb)
            self.assertEqual(env['SM2VR_POSE_EDITOR'], '1')
    def test_missing_pwsh_refuses_without_policy_fallback(self):
        with patch.object(m.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(RuntimeError, 'no policy bypass'):
                m.prepare(3600)
        with self.assertRaisesRegex(ValueError, 'existing pwsh.exe'):
            m.prepare(3600, pwsh=Path('pwsh.exe'))
    def test_bounds_and_fresh_paths(self):
        for seconds in [0, 9, 14401]:
            with self.assertRaises(ValueError):
                m.prepare(seconds)
        with tempfile.TemporaryDirectory() as tmp, patch.object(m, 'ROOT', Path(tmp)):
            self.assertNotEqual(m.prepare(10, True), m.prepare(10, True))

if __name__ == '__main__':
    unittest.main()
