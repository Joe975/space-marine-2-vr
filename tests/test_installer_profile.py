"""The installer's play profile must set exactly the environment the dev launcher sets for the
same switches, so a player gets what headset playtests got."""
from pathlib import Path
import json
import tempfile
import unittest

from installer_support import FIXTURES, REPO, TEMP, run_ps, run_ps_json

BASE = json.loads((REPO / 'installer' / 'launch.json').read_text(encoding='utf-8'))

# Profile change -> the run-ordinary-headset.ps1 switches that select the same thing.
CASES = {
    'shipped': ({}, []),
    'no_two_hand_aim': ({'two_hand_aim': False}, ['-NoTwoHandAim']),
    'openvr': ({'runtime': 'OpenVR'}, ['-Runtime', 'OpenVR']),
    'no_gestures': ({'gestures': False, 'grenade_aim': False}, ['-NoGestures']),
    'haptics_gain': ({'haptics_gain': 0.5}, ['-HapticsGain', '0.5']),
    'trace_and_native_shadows': ({'trace': True, 'native_shadows': True}, ['-Trace', '-NativeShadows']),
    'guard_guide': ({'guard_guide': True}, ['-GuardGuide']),
    'photo_native_pose': ({'photo_native_pose': True}, ['-PhotoNativePose']),
    'left_handed': ({'left_handed': True}, ['-LeftHanded']),
    'left_handed_keep_sticks': ({'left_handed': True, 'left_handed_keep_sticks': True}, ['-LeftHanded', '-LeftHandedKeepSticks']),
    'alternative_controls': ({'alternative_controls': True}, ['-AlternativeControls']),
    'thumbs_up_photo': ({'thumbs_up': 'photo'}, ['-ThumbsUp', 'photo']),
    'thumbs_up_off': ({'thumbs_up': 'off'}, ['-ThumbsUp', 'off']),
    'smooth_turn': ({'turn': 'smooth'}, ['-Turn', 'smooth']),
    'stick_pitch': ({'stick_pitch': True}, ['-StickPitch']),
    'diagnostic_log': ({'diagnostic_log': True}, ['-DiagnosticLog']),
    'per_eye_shadows': ({'shared_shadows': False}, ['-NoSharedShadows']),
    'no_photo_posing': ({'photo_posing': False}, ['-NoPoseEditor']),
    'opt_outs': ({'chainsword_rev': False, 'gaze_camera': False, 'grenade_aim': False,
                  'compact_hud': False, 'upright_torso': False, 'keep_head_visible': True, 'haptics': False},
                 ['-NoChainswordRev', '-NoGazeCamera', '-NoGrenadeAim', '-NoCompactHud',
                  '-NoUprightTorso', '-KeepHeadVisible', '-NoHaptics']),
}


def dev_switches(extra):
    # The HUD and upright torso come with -Controls (27 Oct); the launcher's opt-outs pass through.
    switches = ['-Controls'] + ([] if '-NoGestures' in extra else ['-Gestures'])
    return switches + [s for s in extra if s != '-NoGestures']


class ProfileParityTests(unittest.TestCase):
    def test_plain_controls_gestures_launch_is_what_players_get(self):
        # The drift that cost three playtests their HUD (25-27 Oct): a plain `-Controls -Gestures`
        # launch, with no other switch, must set exactly the shipped installer/launch.json environment.
        TEMP.mkdir(parents=True, exist_ok=True)
        dev = run_ps_json(REPO / 'scripts' / 'run-ordinary-headset.ps1', '-Controls', '-Gestures', '-Tag', 'shipped', '-PrintEnv')
        shipped = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config',
                              dev['SM2VR_ORDINARY_DUMP_DIR'])
        self.assertEqual(dict(sorted(shipped['env'].items())), dev)
        self.assertEqual(shipped['files'][dev['SM2VR_DIAG_SHADOW_REFRESH_CONTROL']], 'shared', 'one sun fit for both eyes (1.0.3)')
        for name in ('SM2VR_POSE_EDITOR', 'SM2VR_TWO_HAND_AIM', 'SM2VR_NATIVE_HUD', 'SM2VR_UPRIGHT_TORSO', 'SM2VR_GAZE_CAMERA', 'SM2VR_GRENADE_AIM', 'SM2VR_HAPTICS'):
            self.assertEqual(dev.get(name), '1', name)

    def test_every_player_toggle_has_a_parity_case(self):
        # A launch.json key without a case here could change the installer's env with no launcher switch to match.
        flipped = {key for changes, _ in CASES.values() for key in changes}
        self.assertEqual(set(BASE) - {'schema', 'controls', 'snap_degrees', 'smooth_turn_speed'} - flipped, set())

    def test_profile_matches_dev_launcher(self):
        TEMP.mkdir(parents=True, exist_ok=True)
        for name, (changes, extra) in CASES.items():
            with self.subTest(name), tempfile.TemporaryDirectory(dir=TEMP) as work:
                dev = run_ps_json(REPO / 'scripts' / 'run-ordinary-headset.ps1', *dev_switches(extra),
                                  '-Tag', 'installer_parity', '-PrintEnv')
                profile = Path(work) / 'launch.json'
                profile.write_text(json.dumps({**BASE, **changes}), encoding='utf-8')
                ours = run_ps_json(FIXTURES / 'profile_env.ps1', profile, REPO / 'config',
                                   dev['SM2VR_ORDINARY_DUMP_DIR'])
                self.assertEqual(dict(sorted(ours['env'].items())), dev)
                shading = Path(dev['SM2VR_ORDINARY_SHADING_CONTROL']).read_text(encoding='ascii').strip()
                self.assertEqual(ours['files'][dev['SM2VR_ORDINARY_SHADING_CONTROL']], shading)
                if 'SM2VR_DIAG_SHADOW_REFRESH_CONTROL' in dev:
                    refresh = Path(dev['SM2VR_DIAG_SHADOW_REFRESH_CONTROL']).read_text(encoding='ascii').strip()
                    self.assertEqual(ours['files'][dev['SM2VR_DIAG_SHADOW_REFRESH_CONTROL']], refresh)

    def test_chase_view_matches_dev_launcher_chase_cam(self):
        # The chase play button must set what -ChaseCam playtests got: no motion controls or gestures,
        # and the game's HUD unless the profile turns it off.
        TEMP.mkdir(parents=True, exist_ok=True)
        for name, (changes, extra) in {'shipped': ({}, []),
                                       'openvr': ({'runtime': 'OpenVR'}, ['-Runtime', 'OpenVR']),
                                       'trace': ({'trace': True}, ['-Trace']),
                                       'no_hud': ({'compact_hud': False}, ['-NoCompactHud']),
                                       'stick_pitch': ({'stick_pitch': True}, ['-StickPitch']),
                                       'diagnostic_log': ({'diagnostic_log': True}, ['-DiagnosticLog'])}.items():
            with self.subTest(name), tempfile.TemporaryDirectory(dir=TEMP) as work:
                dev = run_ps_json(REPO / 'scripts' / 'run-ordinary-headset.ps1', '-ChaseCam', *extra,
                                  '-Tag', 'installer_parity', '-PrintEnv')
                profile = Path(work) / 'launch.json'
                profile.write_text(json.dumps({**BASE, **changes}), encoding='utf-8')
                ours = run_ps_json(FIXTURES / 'profile_env.ps1', profile, REPO / 'config',
                                   dev['SM2VR_ORDINARY_DUMP_DIR'], '-Chase')
                self.assertEqual(dict(sorted(ours['env'].items())), dev)
                self.assertEqual(ours['env']['SM2VR_CHASE_CAM'], '1')
                self.assertEqual(ours['env']['SM2VR_WEAPON_AIM'], '1', 'the crosshair needs the aim ray (17 Dec)')
                self.assertNotIn('SM2VR_CONTROLLERS', ours['env'])
                self.assertEqual(ours['env'].get('SM2VR_NATIVE_HUD'), None if name == 'no_hud' else '1')

    def test_env_off_removes_only_the_named_variables(self):
        # Diagnostic bisection (-EnvOff): the launch is otherwise the normal one.
        TEMP.mkdir(parents=True, exist_ok=True)
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        full = run_ps_json(script, '-Controls', '-Gestures', '-Tag', 'env_off', '-PrintEnv')
        less = run_ps_json(script, '-Controls', '-Gestures', '-Tag', 'env_off', '-PrintEnv',
                           '-EnvOff', 'SM2VR_STEREO, SM2VR_ORDINARY_NATIVE_CREATE')
        self.assertEqual({k: v for k, v in full.items() if k not in ('SM2VR_STEREO', 'SM2VR_ORDINARY_NATIVE_CREATE')}, less)
        self.assertEqual((full['SM2VR_STEREO'], full['SM2VR_ORDINARY_NATIVE_CREATE']), ('1', '1'))
        refused = run_ps(script, '-PrintEnv', '-EnvOff', 'PATH')
        self.assertNotEqual(refused.returncode, 0, 'only SM2VR_* names may be removed')
        more = run_ps_json(script, '-Controls', '-Gestures', '-Tag', 'env_off', '-PrintEnv', '-EnvSet', 'SM2VR_DIAG_NO_NATIVE_REFERENCE=1')
        self.assertEqual(more, {**full, 'SM2VR_DIAG_NO_NATIVE_REFERENCE': '1'})
        self.assertNotEqual(run_ps(script, '-PrintEnv', '-EnvSet', 'PATH=x').returncode, 0, 'only SM2VR_* names may be set')

    def test_main_hand_from_the_app_sets_what_the_launcher_switches_set(self):
        # The app's Main hand box (settings.json) over the packaged profile.
        TEMP.mkdir(parents=True, exist_ok=True)
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        for hand, switches in (('left', ['-LeftHanded']), ('left_sticks', ['-LeftHanded', '-LeftHandedKeepSticks'])):
            with self.subTest(hand), tempfile.TemporaryDirectory(dir=TEMP) as work:
                dev = run_ps_json(script, *dev_switches(switches), '-Tag', 'hand', '-PrintEnv')
                app = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], '-MainHand', hand)
                self.assertEqual(dict(sorted(app['env'].items())), dev)

    def test_turning_from_the_app_sets_what_the_launcher_switch_sets(self):
        # The app's Turning box (settings.json) over the packaged profile; snap is the default.
        TEMP.mkdir(parents=True, exist_ok=True)
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        dev = run_ps_json(script, *dev_switches(['-Turn', 'smooth']), '-Tag', 'turn', '-PrintEnv')
        app = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], '-Turn', 'smooth')
        self.assertEqual(dict(sorted(app['env'].items())), dev)
        self.assertEqual((dev['SM2VR_SMOOTH_TURN'], dev['SM2VR_SMOOTH_TURN_SPEED']), ('1', '120'))
        snap = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], '-Turn', 'snap')
        self.assertNotIn('SM2VR_SMOOTH_TURN', snap['env'])
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', work, '-Turn', 'Smooth').returncode, 0)
            profile = Path(work) / 'launch.json'
            profile.write_text(json.dumps({**BASE, 'smooth_turn_speed': 1000}), encoding='utf-8')
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work).returncode, 0)
            for bad in ('20', '400', 'fast'):
                self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', work, '-Turn', 'smooth', '-TurnSpeed', bad).returncode, 0, bad)
        # The app's Speed box sets the rate the DLL reads.
        fast = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], '-Turn', 'smooth', '-TurnSpeed', '200')
        self.assertEqual((fast['env']['SM2VR_SMOOTH_TURN'], fast['env']['SM2VR_SMOOTH_TURN_SPEED']), ('1', '200'))

    def test_stick_pitch_from_the_app_sets_what_the_launcher_switch_sets(self):
        # Issue #18: the app's "Right stick tilts view" box (settings.json) over the packaged profile, off by default.
        TEMP.mkdir(parents=True, exist_ok=True)
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        self.assertIs(BASE['stick_pitch'], False, 'shipped off')
        dev = run_ps_json(script, *dev_switches(['-StickPitch']), '-Tag', 'stick', '-PrintEnv')
        app = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], '-StickPitch', 'true')
        self.assertEqual(dict(sorted(app['env'].items())), dev)
        self.assertEqual(dev['SM2VR_STICK_PITCH'], '1')
        chase = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], '-StickPitch', 'true', '-Chase')
        self.assertEqual(chase['env']['SM2VR_STICK_PITCH'], '1')
        for unchosen in ([], ['-StickPitch', 'false']):
            with self.subTest(unchosen):
                plain = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], *unchosen)
                self.assertNotIn('SM2VR_STICK_PITCH', plain['env'])
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            profile = Path(work) / 'launch.json'
            profile.write_text(json.dumps({**BASE, 'stick_pitch': True}), encoding='utf-8')
            off = run_ps_json(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work, '-StickPitch', 'false')
            self.assertNotIn('SM2VR_STICK_PITCH', off['env'], 'the box wins over the profile')
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', work, '-StickPitch', 'yes').returncode, 0)
        self.assertNotEqual(run_ps(script, '-StickPitch', '-PrintEnv').returncode, 0, 'needs -Controls or -ChaseCam')

    def test_diagnostic_log_from_the_app_sets_what_the_launcher_switch_sets(self):
        # Issue #4: the app's "Diagnostic logging" box (settings.json) over the packaged profile, off by default.
        TEMP.mkdir(parents=True, exist_ok=True)
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        self.assertIs(BASE['diagnostic_log'], False, 'shipped off')
        dev = run_ps_json(script, *dev_switches(['-DiagnosticLog']), '-Tag', 'diaglog', '-PrintEnv')
        app = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config',
                          dev['SM2VR_ORDINARY_DUMP_DIR'], '-DiagnosticLog', 'true')
        self.assertEqual(dict(sorted(app['env'].items())), dev)
        self.assertEqual(dev['SM2VR_DIAG_FALLBACK_LOG'], '1')
        chase = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config',
                            dev['SM2VR_ORDINARY_DUMP_DIR'], '-DiagnosticLog', 'true', '-Chase')
        self.assertEqual(chase['env']['SM2VR_DIAG_FALLBACK_LOG'], '1')
        for unchosen in ([], ['-DiagnosticLog', 'false']):
            with self.subTest(unchosen):
                plain = run_ps_json(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config',
                                    dev['SM2VR_ORDINARY_DUMP_DIR'], *unchosen)
                self.assertNotIn('SM2VR_DIAG_FALLBACK_LOG', plain['env'])
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            profile = Path(work) / 'launch.json'
            profile.write_text(json.dumps({**BASE, 'diagnostic_log': True}), encoding='utf-8')
            off = run_ps_json(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work, '-DiagnosticLog', 'false')
            self.assertNotIn('SM2VR_DIAG_FALLBACK_LOG', off['env'], 'the box wins over the profile')
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', work, '-DiagnosticLog', 'yes').returncode, 0)

    def test_alternative_controls_from_the_app_set_what_the_launcher_switch_sets(self):
        # The app's "Alternative control scheme" box (settings.json) over the packaged profile, off by default.
        TEMP.mkdir(parents=True, exist_ok=True)
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        self.assertIs(BASE['alternative_controls'], False, 'shipped off')
        dev = run_ps_json(script, *dev_switches(['-AlternativeControls']), '-Tag', 'alternative', '-PrintEnv')
        env = lambda *args, profile=REPO / 'installer' / 'launch.json': run_ps_json(  # noqa: E731
            FIXTURES / 'profile_env.ps1', profile, REPO / 'config', dev['SM2VR_ORDINARY_DUMP_DIR'], *args)['env']
        self.assertEqual(dict(sorted(env('-Alternative', 'true').items())), dev)
        self.assertEqual(dev['SM2VR_ALT_CONTROLS'], '1')
        self.assertNotIn('SM2VR_ALT_CONTROLS', env())
        self.assertNotIn('SM2VR_ALT_CONTROLS', env('-Alternative', 'false'))
        self.assertNotIn('SM2VR_ALT_CONTROLS', env('-Alternative', 'true', '-Chase'), 'the chase camera is played with a gamepad')
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            profile = Path(work) / 'launch.json'
            profile.write_text(json.dumps({**BASE, 'alternative_controls': True}), encoding='utf-8')
            self.assertNotIn('SM2VR_ALT_CONTROLS', env('-Alternative', 'false', profile=profile), 'the box wins over the profile')
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', REPO / 'installer' / 'launch.json', REPO / 'config', work, '-Alternative', 'yes').returncode, 0)
        self.assertNotEqual(run_ps(script, '-AlternativeControls', '-PrintEnv').returncode, 0, 'needs -Controls')

    def test_main_hand_right_wins_over_the_profile_and_none_leaves_it(self):
        TEMP.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            profile = Path(work) / 'launch.json'
            profile.write_text(json.dumps({**BASE, 'left_handed': True}), encoding='utf-8')
            chosen = run_ps_json(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work, '-MainHand', 'right')
            self.assertNotIn('SM2VR_LEFT_HANDED', chosen['env'])
            unchosen = run_ps_json(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work)
            self.assertEqual(unchosen['env']['SM2VR_LEFT_HANDED'], '1')

    def test_bad_main_hands_are_refused(self):
        TEMP.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as work:
            profile = Path(work) / 'launch.json'
            profile.write_text(json.dumps(BASE), encoding='utf-8')
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work, '-MainHand', 'Left').returncode, 0)
            profile.write_text(json.dumps({**BASE, 'runtime': 'OpenVR'}), encoding='utf-8')
            self.assertNotEqual(run_ps(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work, '-MainHand', 'left').returncode, 0)

    def test_left_handed_switches_are_refused_without_their_needs(self):
        script = REPO / 'scripts' / 'run-ordinary-headset.ps1'
        for switches in (['-LeftHanded'], ['-Controls', '-LeftHanded', '-Runtime', 'OpenVR'], ['-Controls', '-LeftHandedKeepSticks']):
            with self.subTest(switches):
                self.assertNotEqual(run_ps(script, *switches, '-PrintEnv').returncode, 0)

    def test_inconsistent_profiles_are_refused(self):
        TEMP.mkdir(parents=True, exist_ok=True)
        for changes in ({'controls': False}, {'gestures': False}, {'runtime': 'openxr'}, {'snap_degrees': 0}, {'haptics_gain': 3},
                        {'left_handed': True, 'runtime': 'OpenVR'}, {'left_handed_keep_sticks': True}, {'thumbs_up': 'Photo'}, {'thumbs_up': 'photo', 'controls': False, 'gestures': False, 'grenade_aim': False,
                         'upright_torso': False, 'compact_hud': False, 'haptics': False}):
            with self.subTest(changes), tempfile.TemporaryDirectory(dir=TEMP) as work:
                profile = Path(work) / 'launch.json'
                profile.write_text(json.dumps({**BASE, **changes}), encoding='utf-8')
                result = run_ps(FIXTURES / 'profile_env.ps1', profile, REPO / 'config', work)
                self.assertNotEqual(result.returncode, 0, result.stdout)


if __name__ == '__main__':
    unittest.main()
