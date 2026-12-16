"""Drive the opt-in photo editor through its real test-controller mailbox.

Requires an owned -Controls -PoseEditor -TestDriver -ScriptedHead launch and game
foreground. Enter photo mode first (config/test_driver/pose_editor_entry.json).
No native writes or focus bypass: scripts retain the production driver's guards.
Run `view` before `drag` so the known idle controller frame calibrates targeting.
Receipts and exact scripts go under build/pose_editor/validation (gitignored).
"""
from __future__ import annotations
import argparse
import json
import math
from pathlib import Path
import time
import uuid
import vr_test_driver as driver

ROOT = Path(__file__).resolve().parents[1]
STATE = ROOT / 'build/pose_editor/state.json'
OUT = ROOT / 'build/pose_editor/validation'
HEAD = [-.6, 1.0, -2.0, 172, -20, 0]
DEFAULTS = [driver.DEFAULT_LEFT, driver.DEFAULT_RIGHT]


def state():
    for _ in range(20):
        try:
            if time.time() - STATE.stat().st_mtime > 2:
                raise RuntimeError('editor receipt is stale')
            return json.loads(STATE.read_text())
        except (OSError, ValueError):
            time.sleep(.05)
    raise RuntimeError('no readable editor receipt')


def status(directory):
    try:
        return json.loads((directory / 'status.json').read_text())
    except (OSError, ValueError):
        return {}


def stop(directory):
    driver.write_request(directory, 'STOP ' + uuid.uuid4().hex + '\n')
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        if status(directory).get('state') not in ('running', 'preroll'):
            time.sleep(.2)
            return
        time.sleep(.05)
    raise RuntimeError('previous test script did not stop')


def queue(directory, frames, duration=120000):
    stop(directory)
    identity = uuid.uuid4().hex
    script = {'mode': 'scripted_head', 'duration_ms': duration, 'frames': frames}
    text = driver.compile_script(script, identity)
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / (identity + '.json')).write_text(json.dumps(script, indent=2))
    driver.write_request(directory, text)
    return identity


def until(directory, identity, ms):
    deadline = time.monotonic() + ms/1000 + 6
    while time.monotonic() < deadline:
        report = status(directory)
        if report.get('id') == identity:
            if report.get('state') not in ('running', 'preroll'):
                raise RuntimeError(f'test driver stopped: {report}')
            if report.get('elapsed_ms', 0) >= ms:
                return state()
        time.sleep(.05)
    raise RuntimeError(f'test driver did not reach {ms}ms: {status(directory)}')


def frame(ms, **values):
    return {'ms': ms, 'head': HEAD, **values}


def local_target(snapshot, hand, world):
    """Inverse of the observed idle physical controller's world mapping.

    Idle script hands have identity rotation in the level head frame. Its world
    rows therefore give the exact orientation/scale used by the production input
    callback, without assuming actor yaw, camera handedness or room recenter.
    """
    matrix = snapshot['hands'][hand]
    if not snapshot['input_active'] or matrix is None:
        raise RuntimeError('view script must be active before targeting a node')
    offset = [(world[k]-matrix[12+k])/snapshot['units'] for k in range(3)]
    result = [DEFAULTS[hand][axis] + sum(offset[k]*matrix[axis*4+k] for k in range(3)) for axis in range(3)]
    if any(abs(v)>2 for v in result):
        raise RuntimeError(f'node outside bounded physical controller reach: {result}')
    return result + [0, 0, 0]


def view(directory):
    identity = queue(directory, [frame(0), frame(120000)])
    result = until(directory, identity, 1000)
    if not result['ready'] or not result['input_active']:
        raise RuntimeError(f'photo editor is not ready: {result.get("failed")}')
    return result


def allowed_locals(snapshot, name):
    allowed = {name, name + '_glove'}
    if name in ('HANDL', 'HANDR'):
        allowed.add('forearm_L' if name == 'HANDL' else 'forearm_R')
    for weapon, wrist in snapshot.get('weapon_parents', {}).items():
        bone = snapshot['names'].index(wrist)
        while bone >= 0:
            if snapshot['names'][bone] == name:
                allowed.add(weapon)
                break
            bone = snapshot['parents'][bone]
    return allowed


def verify_anchor(before, after, name):
    handle = next(h for h in before['handles'] if h['name'] == name)
    if handle.get('anchored'):
        bone = before['names'].index(name)
        if before['locals'][bone][12:15] != after['locals'][bone][12:15]:
            raise RuntimeError(f'anchored joint stretched: {name}')


def drag(directory, name, hand=1, distance=.08, roll=25):
    # Restore known idle hand transforms without changing the current edited pose.
    before = view(directory)
    node = next(h for h in before['handles'] if h['name'] == name)
    pose = local_target(before, hand, node['point'])
    moved = pose.copy();moved[0] += distance;moved[5] += roll
    key = 'right' if hand else 'left'
    trigger = 'fire' if hand else 'aim'
    frames = [frame(0, **{key: pose}), frame(700, **{key: pose}),
              frame(800, **{key: pose, trigger: 1}), frame(1200, **{key: pose, trigger: 1}),
              frame(2300, **{key: moved, trigger: 1}), frame(3000, **{key: moved, trigger: 1}),
              frame(3200, **{key: moved}), frame(4000), frame(120000)]
    identity = queue(directory, frames)
    # Read during the fixed target hold, allowing the asynchronous 100 ms native
    # receipt to catch up before controller motion begins at 1200 ms.
    reached = until(directory, identity, 1000)
    actual = reached['hands'][hand]
    reach_error = math.dist(actual[12:15], node['point']) / before['units']
    if reach_error > .015:
        raise RuntimeError(f'production controller target mismatch: {reach_error}m')
    held = until(directory, identity, 2600)
    if held.get('selected') != name or not held['ready']:
        raise RuntimeError(f'grab failed for {name}: selected={held.get("selected")} ready={held["ready"]}')
    after = until(directory, identity, 4500)
    if not after['ready'] or after.get('selected') is not None:
        raise RuntimeError('pose did not remain valid after release')
    if before['generation'] != after['generation'] or before['actor'] != after['actor']:
        raise RuntimeError('native publication/owner changed during frozen gesture')
    changed = [n for n, a, b in zip(before['names'], before['locals'], after['locals']) if a != b]
    allowed = allowed_locals(before, name)
    if name not in changed or not set(changed) <= allowed:
        raise RuntimeError(f'upstream/unrelated local changed: {changed}, allowed={allowed}')
    verify_anchor(before, after, name)
    if before['viewer_anchor'] != after['viewer_anchor'] or before['units'] != after['units']:
        raise RuntimeError('camera/scale moved during trigger manipulation')
    receipt = {'node': name, 'hand': hand, 'id': identity, 'reach_error_metres': reach_error,
               'changed': changed, 'before': before, 'held': held, 'after': after}
    (OUT / (name + '.receipt.json')).write_text(json.dumps(receipt))
    return {'node': name, 'hand': hand, 'changed': changed, 'reach_error_metres': reach_error,
            'native_commits': after['commits']-before['commits']}


def button(directory, reset=False, exit=False, photo=False):
    key = 'menu' if exit else 'finisher' if photo else 'interact'
    release = 1700 if reset or exit else 400
    identity = queue(directory, [frame(0), frame(200, buttons=[key]), frame(release), frame(2400), frame(120000)])
    return until(directory, identity, 2600)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('view', 'drag', 'undo', 'reset', 'exit', 'photo', 'all'))
    parser.add_argument('node', nargs='?', default='CENTRE')
    parser.add_argument('--hand', type=int, choices=(0, 1), default=1)
    args = parser.parse_args();directory = driver.mailbox(None)
    if args.command == 'view':
        result = view(directory);print(json.dumps({k:result[k] for k in ('ready', 'markers', 'commits', 'units')}), flush=True)
    elif args.command == 'drag':
        print(json.dumps(drag(directory, args.node, args.hand)), flush=True)
    elif args.command == 'all':
        baseline = view(directory);results = []
        for index, handle in enumerate(baseline['handles']):
            result = drag(directory, handle['name'], index % 2, .02, 12)
            results.append(result);print(json.dumps(result), flush=True)
        reset = button(directory, reset=True)
        if reset['locals'] != baseline['locals']:
            raise RuntimeError('hold reset failed to restore complete entry pose')
        (OUT / 'all-results.json').write_text(json.dumps({'results':results, 'exact_reset':True}, indent=2))
    else:
        result = button(directory, reset=args.command=='reset', exit=args.command=='exit', photo=args.command=='photo')
        print(json.dumps({k:result.get(k) for k in ('ready', 'selected', 'revision', 'commits')}), flush=True)


if __name__ == '__main__':
    main()
