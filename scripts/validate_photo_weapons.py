"""Exercise native photo weapon handles through the production controller driver.

Requires a focused, owned -Controls -PoseEditor -TestDriver -ScriptedHead launch
already in photo mode. This uses the driver's normal focus and lifetime guards.
The optional snapshot directory is that launch's EyeSnapshots output directory.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import time
import validate_photo_pose as pose


def roots(snapshot):
    return {f"{a['actor']}:{a['instance']}": a['world'] for a in snapshot['attachments']}


def follows(snapshot, bone, ancestor):
    index = snapshot['names'].index(bone)
    while index >= 0:
        if snapshot['names'][index] == ancestor:
            return True
        index = snapshot['parents'][index]
    return False


def verify_edit(before, after, node):
    if not after['ready'] or after['failed']:
        raise RuntimeError('native editor refused the weapon update')
    affected = {a['bone'] for a in before['attachments'] if follows(before, a['bone'], node)}
    affected.update(bone for bone, wrist in before.get('weapon_parents', {}).items() if follows(before, wrist, node))
    expected = {f"{a['actor']}:{a['instance']}" for a in before['attachments'] if a['bone'] in affected}
    changed = {key for key, matrix in roots(before).items() if roots(after).get(key) != matrix}
    if not expected or set(roots(before)) != set(roots(after)) or changed != expected:
        raise RuntimeError(f'unexpected native attachment changes: {changed}, expected {expected}')
    return sorted(affected)


def verify_reset(baseline, reset):
    if not reset['ready'] or reset['failed'] or reset['locals'] != baseline['locals'] or roots(reset) != roots(baseline):
        raise RuntimeError('reset did not restore exact body locals and native weapon roots')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--snapshots', type=Path)
    args = parser.parse_args()
    if args.snapshots and (not args.snapshots.is_absolute() or not args.snapshots.is_dir()):
        parser.error('--snapshots must be an existing absolute launch output directory')
    directory = pose.driver.mailbox(None)
    baseline = pose.view(directory)
    weapon_handles = [h['name'] for h in baseline['handles'] if h['weapon']]
    if not weapon_handles or set(weapon_handles) != {a['bone'] for a in baseline['attachments']}:
        raise RuntimeError('native attachment and weapon handle sets do not match')
    out = pose.ROOT / 'build/pose_editor/weapon-validation'
    out.mkdir(parents=True, exist_ok=True)

    def save(name, snapshot):
        (out / (name + '.json')).write_text(json.dumps(snapshot))
        if args.snapshots:
            (args.snapshots / 'request.txt').write_text(name)
            time.sleep(1)

    save('weapon_baseline', baseline)
    wrist = baseline.get('weapon_parents', {}).get('Gun_pose')
    if not wrist:
        wrist = next((hand for hand in ('HANDR', 'HANDL') if any(follows(baseline, a['bone'], hand) for a in baseline['attachments'])), None)
    arm = ['ARM2R', 'HANDR', 'ARM1R'] if wrist == 'HANDR' else ['ARM2L', 'HANDL', 'ARM1L'] if wrist == 'HANDL' else []
    results = []
    for node in arm + weapon_handles:
        before = pose.view(directory)
        result = pose.drag(directory, node, distance=.12, roll=35)
        after = pose.state()
        result['native_instances_changed'] = verify_edit(before, after, node)
        save('weapon_' + node, after)
        results.append(result)
        print(json.dumps(result), flush=True)
        reset = pose.button(directory, reset=True)
        verify_reset(baseline, reset)
    save('weapon_reset', reset)
    (out / 'result.json').write_text(json.dumps({'baseline': baseline, 'results': results, 'reset': reset, 'exact_native_reset': True}, indent=2))
    print('native weapon tree and exact reset passed', flush=True)


if __name__ == '__main__':
    main()
