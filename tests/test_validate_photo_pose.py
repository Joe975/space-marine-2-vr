"""Coordinate receipt checks for the real-path photo posing driver; no game needed."""
import math
import sys
import unittest
from unittest.mock import patch
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import validate_photo_pose as pose
import validate_photo_weapons as weapons


class TargetingTests(unittest.TestCase):
    def test_anchor_receipt_rejects_stretching_but_allows_torso_and_weapon_travel(self):
        before = {'names': ['HEAD'], 'handles': [{'name': 'HEAD', 'anchored': True}], 'locals': [[0]*12+[1, 2, 3, 1]]}
        after = {**before, 'locals': [[0]*12+[4, 2, 3, 1]]}
        pose.verify_anchor(before, before, 'HEAD')
        with self.assertRaisesRegex(RuntimeError, 'anchored joint stretched'):
            pose.verify_anchor(before, after, 'HEAD')
        for name in ('CENTRE', 'Gun_pose'):
            free = {**before, 'names': [name], 'handles': [{'name': name, 'anchored': False}]}
            pose.verify_anchor(free, after, name)

    def test_native_weapon_receipts_require_the_separate_visual_instance_to_move(self):
        before = {'ready': True, 'failed': False, 'locals': [1], 'attachments': [
            {'bone': 'Gun_pose', 'actor': 1, 'instance': 11, 'world': [1]}, {'bone': 'melee_weapon_pivot', 'actor': 2, 'instance': 22, 'world': [2]}],
            'names': ['CENTRE', 'HANDR', 'Gun_pose', 'melee_weapon_pivot'], 'parents': [-1, 0, 0, 0], 'weapon_parents': {'Gun_pose': 'HANDR'}}
        after = {**before, 'attachments': [{**before['attachments'][0], 'world': [3]}, before['attachments'][1]]}
        self.assertEqual(weapons.verify_edit(before, after, 'HANDR'), ['Gun_pose'])
        with self.assertRaisesRegex(RuntimeError, 'unexpected native'):
            weapons.verify_edit(before, before, 'HANDR')
        weapons.verify_reset(before, before)
        with self.assertRaisesRegex(RuntimeError, 'exact body locals and native'):
            weapons.verify_reset(before, after)

    def test_two_instances_on_one_native_wrist_bone_are_both_verified(self):
        before = {'ready': True, 'failed': False, 'locals': [1], 'names': ['CENTRE', 'HANDR', 'GUN_R'], 'parents': [-1, 0, 1], 'attachments': [
            {'bone': 'GUN_R', 'actor': 1, 'instance': 11, 'world': [1]}, {'bone': 'GUN_R', 'actor': 2, 'instance': 22, 'world': [2]}]}
        partial = {**before, 'attachments': [{**before['attachments'][0], 'world': [3]}, before['attachments'][1]]}
        complete = {**partial, 'attachments': [partial['attachments'][0], {**before['attachments'][1], 'world': [4]}]}
        with self.assertRaisesRegex(RuntimeError, 'unexpected native'):
            weapons.verify_edit(before, partial, 'HANDR')
        self.assertEqual(weapons.verify_edit(before, complete, 'HANDR'), ['GUN_R'])
        with self.assertRaisesRegex(RuntimeError, 'exact body locals and native'):
            weapons.verify_reset(before, partial)

    def test_weapon_follow_validation_only_allows_the_held_hand_branch(self):
        snapshot = {'names': ['CENTRE', 'ARM1R', 'HANDR', 'HANDL', 'Gun_pose'],
                    'parents': [-1, 0, 1, 0, 0], 'weapon_parents': {'Gun_pose': 'HANDR'}}
        self.assertIn('Gun_pose', pose.allowed_locals(snapshot, 'ARM1R'))
        self.assertIn('Gun_pose', pose.allowed_locals(snapshot, 'HANDR'))
        self.assertNotIn('Gun_pose', pose.allowed_locals(snapshot, 'HANDL'))

    def test_settled_view_accepts_proximity_hidden_overlay(self):
        snapshot = {'ready': True, 'input_active': True, 'markers': 0}
        with patch.object(pose, 'queue', return_value='view'), patch.object(pose, 'until', return_value=snapshot):
            self.assertEqual(pose.view(Path('C:/unused')), snapshot)

    def test_observed_controller_basis_inverts_viewer_scale_yaw_and_translation(self):
        for units in (.2, 1.45, 12):
            for yaw in (-2, 0, 1.7):
                c, s = math.cos(yaw), math.sin(yaw)
                matrix = [c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 3, 7, -2, 1]
                for hand in (0, 1):
                    requested = [.6, -.8, -.7]
                    offset = [requested[k] - pose.DEFAULTS[hand][k] for k in range(3)]
                    world = [matrix[12+j] + units*sum(offset[k]*matrix[k*4+j] for k in range(3)) for j in range(3)]
                    actual = pose.local_target({'hands': [matrix, matrix], 'units': units, 'input_active': True}, hand, world)
                    for expected, value in zip(requested, actual):
                        self.assertAlmostEqual(expected, value, places=6)

    def test_missing_input_and_out_of_range_hand_remain_refusals(self):
        with self.assertRaisesRegex(RuntimeError, 'view script'):
            pose.local_target({'input_active': False, 'hands': [None, None]}, 0, [0, 0, 0])
        matrix = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
        with self.assertRaisesRegex(RuntimeError, 'bounded physical'):
            pose.local_target({'input_active': True, 'hands': [matrix, matrix], 'units': 1}, 0, [5, 0, 0])


if __name__ == '__main__':
    unittest.main()
