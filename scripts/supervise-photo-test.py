"""Detached, read-only process evidence for a later authorized headset test.
No process termination, installation, registry settings or automated UI input.
"""
import argparse
import ctypes
from ctypes import wintypes as w
import datetime as dt
import json
import os
from pathlib import Path
import subprocess
import shutil
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]

def utc():
    return dt.datetime.now(dt.timezone.utc).isoformat()

def write(path, value):
    tmp = path.with_suffix('.tmp')
    tmp.write_text(json.dumps(value, indent=2), encoding='utf-8')
    os.replace(tmp, path)

class RetainedProcess:
    """Query/synchronize only; validate path and exact creation FILETIME before adoption."""
    def __init__(self, receipt):
        k = ctypes.WinDLL('kernel32', use_last_error=True)
        k.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
        k.OpenProcess.restype = w.HANDLE
        k.CloseHandle.argtypes = [w.HANDLE]
        k.QueryFullProcessImageNameW.argtypes = [w.HANDLE, w.DWORD, w.LPWSTR, ctypes.POINTER(w.DWORD)]
        k.GetProcessTimes.argtypes = [w.HANDLE] + [ctypes.POINTER(w.FILETIME)] * 4
        k.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
        k.GetExitCodeProcess.argtypes = [w.HANDLE, ctypes.POINTER(w.DWORD)]
        self.k = k
        self.handle = k.OpenProcess(0x1000 | 0x100000, False, receipt['pid'])
        if not self.handle:
            raise OSError(ctypes.get_last_error(), 'OpenProcess failed; no process adopted')
        try:
            size = w.DWORD(32768)
            buf = ctypes.create_unicode_buffer(size.value)
            times = [w.FILETIME() for _ in range(4)]
            if not k.QueryFullProcessImageNameW(self.handle, 0, buf, ctypes.byref(size)) or not k.GetProcessTimes(self.handle, *[ctypes.byref(t) for t in times]):
                raise OSError('Process identity unavailable')
            created = (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime
            if os.path.normcase(buf.value) != os.path.normcase(receipt['executable']) or created != int(receipt['created_filetime']):
                raise ValueError('Process identity mismatch; no process adopted')
            self.identity = dict(receipt)
        except BaseException:
            self.close()
            raise
    def poll(self):
        result = self.k.WaitForSingleObject(self.handle, 0)
        if result == 258:
            return None
        if result != 0:
            raise OSError('Process wait failed')
        code = w.DWORD()
        if not self.k.GetExitCodeProcess(self.handle, ctypes.byref(code)):
            raise OSError('Exit code unavailable')
        return code.value
    def close(self):
        if self.handle:
            self.k.CloseHandle(self.handle)
            self.handle = None

def supervise(folder):
    config = json.loads((folder / 'request.json').read_text())
    state = {'started_utc': utc(), 'supervisor_pid': os.getpid(), 'game': 'not_observed',
             'second_chance_capture': 'not_configured', 'launcher_exit': None}
    game = None
    try:
        with (folder/'launcher.stdout.log').open('xb') as out, (folder/'launcher.stderr.log').open('xb') as err:
            p = subprocess.Popen(config['argv'], cwd=ROOT, stdin=subprocess.DEVNULL, stdout=out, stderr=err,
                                 creationflags=subprocess.CREATE_NO_WINDOW)
            state['launcher_pid'] = p.pid
            deadline = time.monotonic() + config['seconds'] + 300
            write(folder/'status.json', state)
            while time.monotonic() < deadline:
                if game is None and state['game'] == 'not_observed' and not config.get('probe'):
                    receipts = list((ROOT/'build'/'run').glob('*_' + config['tag'] + '/owned-process.json'))
                    if len(receipts) > 1:
                        state['game'] = 'ambiguous_receipts'
                    elif receipts:
                        try:
                            receipt = json.loads(receipts[0].read_text(encoding='utf-8-sig'))
                            game = RetainedProcess(receipt)
                            state['game'] = 'observing_retained_handle'
                            state['game_identity'] = receipt
                            state['run_directory'] = str(receipts[0].parent)
                        except json.JSONDecodeError:
                            pass  # Set-Content may still be writing the fresh receipt; retry boundedly.
                        except (OSError, ValueError, KeyError) as error:
                            state['game'] = 'identity_unavailable'
                            state['game_error'] = str(error)
                if game:
                    code = game.poll()
                    if code is not None:
                        state['game_exit'] = {'code': code, 'observed_utc': utc(), 'source': 'retained_handle'}
                        state['game'] = 'exited'
                        game.close()
                        game = None
                state['launcher_exit'] = p.poll()
                state['heartbeat_utc'] = utc()
                write(folder/'status.json', state)
                if state['launcher_exit'] is not None and game is None:
                    break
                time.sleep(.25)
            else:
                state['monitor_deadline_reached'] = True
            state['finished_utc'] = utc()
            # Never kill processes here: existing launcher's ownership and cleanup remain authoritative.
            write(folder/'status.json', state)
    except BaseException as error:
        state['supervisor_error'] = repr(error)
        state['finished_utc'] = utc()
        write(folder/'status.json', state)
        raise
    finally:
        if game:
            game.close()

def prepare(seconds, probe=False, gunstrike_ab=False, pwsh=None, *, look_perf=False):
    if not 10 <= seconds <= 14400:
        raise ValueError('seconds must be between 10 and 14400')
    if pwsh is not None and (pwsh.name.lower() != 'pwsh.exe' or not pwsh.is_absolute() or not pwsh.is_file()):
        raise ValueError('--pwsh requires the absolute path to an existing pwsh.exe')
    shell = None
    if not probe:
        shell = str(pwsh) if pwsh is not None else shutil.which('pwsh.exe')
        if not shell:
            raise RuntimeError('PowerShell 7 (pwsh.exe) is required; no policy bypass or legacy fallback is used')
    tag = 'photo_supervised_' + dt.datetime.now().strftime('%Y%m%d_%H%M%S') + '_' + uuid.uuid4().hex[:8]
    folder = ROOT/'build'/'supervised'/tag
    folder.mkdir(parents=True, exist_ok=False)
    if probe:
        argv = [sys.executable, '-c', 'import time; print("harmless probe", flush=True); time.sleep(10); raise SystemExit(7)']
    else:
        env_flags = ['SM2VR_POSE_EDITOR_BREADCRUMBS=' + str(folder/'pose-breadcrumbs.log')]
        argv = [shell, '-NoProfile', '-NonInteractive', '-File', str(ROOT/'scripts'/'run-ordinary-headset.ps1'),
                '-Seconds', str(seconds), '-Tag', tag, '-Controls', '-Gestures', '-PoseEditor', '-Trace']
        if look_perf:
            argv.extend(['-Turn', 'Smooth', '-StickPitch', '-SharedShadows', '-EarlyOpenXrHandoff',
                         '-HzbControl', 'shared_stable'])
        if gunstrike_ab:
            argv.append('-EyeSnapshots')
            env_flags.append('SM2VR_DIAG_GUNSTRIKE_AB=1')
        argv.extend(['-EnvSet', ','.join(env_flags)])
    write(folder/'request.json', {'argv': argv, 'seconds': seconds, 'tag': tag, 'probe': probe, 'requested_utc': utc()})
    return folder

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--launch', action='store_true', help='Start the game; only after reserving session:game-vr')
    action.add_argument('--probe', action='store_true', help='Harmless 10-second detached process, no game/VR')
    action.add_argument('--supervise', type=Path, help=argparse.SUPPRESS)
    parser.add_argument('--seconds', type=int, default=3600)
    parser.add_argument('--gunstrike-ab', action='store_true', help='Include F10 crosshair A/B and F7 stereo capture')
    parser.add_argument('--look-perf', action='store_true',
                        help='Use smooth turn, gamepad pitch, shared sun shadows and early OpenXR handoff')
    parser.add_argument('--pwsh', type=Path, help='Absolute path to PowerShell 7 if it is outside PATH')
    args = parser.parse_args()
    if args.look_perf and not args.launch:
        parser.error('--look-perf requires --launch')
    if args.gunstrike_ab and not args.launch:
        parser.error('--gunstrike-ab requires --launch')
    if args.pwsh and not args.launch:
        parser.error('--pwsh requires --launch')
    if os.name != 'nt':
        parser.error('Windows only')
    if args.supervise:
        supervise(args.supervise.resolve())
        return
    folder = prepare(args.seconds, args.probe, args.gunstrike_ab, args.pwsh, look_perf=args.look_perf)
    with (folder/'supervisor.stdout.log').open('xb') as out, (folder/'supervisor.stderr.log').open('xb') as err:
        # Break out of the caller's job or fail. Never quietly fall back to the fragile tool lifetime.
        proc = subprocess.Popen([sys.executable, str(Path(__file__).resolve()), '--supervise', str(folder)],
                                cwd=ROOT, stdin=subprocess.DEVNULL, stdout=out, stderr=err, close_fds=True,
                                creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_BREAKAWAY_FROM_JOB)
    write(folder/'handoff.json', {'supervisor_pid': proc.pid, 'created_utc': utc(), 'folder': str(folder)})
    print(folder)

if __name__ == '__main__':
    main()
