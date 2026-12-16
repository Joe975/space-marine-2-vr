import sys
import unittest
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
from analyze_xr_ready_timing import analyze


def row(name,start,duration,key):
    return {'event':name,'qpc_start_ms':start,'duration_ms':duration,'value':key,'thread':'42'}


class XrReadyTimingTests(unittest.TestCase):
    def test_pose_age_at_predicted_display_uses_submit_stamp_and_thread(self):
        rows = [
            row('pair_submitted',30.25,0,23.25),
            row('xr_hud_predicted_display',42,10,9),
            row('xr_hud_projection_done',30,0,9),
            dict(row('pair_submitted',30.1,0,88),thread='55'),
            row('pair_submitted',18,0,23.25),
        ]
        result = analyze(rows,20,30)
        self.assertEqual(result['joined'],0)
        ages = result['intervals_ms']['pose_to_predicted_ms']
        self.assertEqual(ages['count'],1)
        self.assertEqual(ages['p50'],35)
        for bad in (rows[1:],rows[:1]+rows[2:],rows+[row('pair_submitted',30.7,0,8)],
                    rows+[row('xr_hud_projection_done',30.2,0,10)],
                    rows[1:]+[row('pair_submitted',31.01,0,5)]):
            self.assertNotIn('pose_to_predicted_ms',analyze(bad,20,30)['intervals_ms'])

    def test_joins_by_render_and_dispatch_and_counts_earlier_projection(self):
        rows = [
            row('openxr_wait_frame_cpu',30,2,0),
            row('openxr_wait_frame_cpu',44,1,0),
            row('xr_hud_projection_wait',30,2,20),
            row('xr_hud_projection_done',34,0,20),
            row('xr_hud_predicted_display',40,10,20),
            row('ordinary_bridge_begin',13,0,21),
            row('ordinary_bridge_dispatch',13,0,101),
            row('bridge_left_gpu',25,1,21),
            row('bridge_right_gpu',26,1,21),
            row('ordinary_bridge_worker_ready',31,0,21),
            row('ordinary_submit_accepted_cpu',43,0,101),
            row('xr_hud_projection_wait',44,1,21),
            row('xr_hud_projection_done',46,0,21),
            row('xr_hud_predicted_display',50,10,21),
        ]
        result = analyze(rows,0,100)
        self.assertEqual(result['joined'],1)
        self.assertEqual(result['gpu_before_previous_wait_start'],1)
        self.assertEqual(result['worker_before_previous_wait_start'],0)
        self.assertEqual(result['worker_before_previous_wait_return'],1)
        self.assertEqual(result['worker_one_period_early'],1)
        self.assertEqual(result['earlier_wait_estimates'],0)
        self.assertEqual(analyze(rows[:-1],0,100)['joined'],0)
        # There is now a skipped prediction and the previous worker transfer has
        # exited by the hypothetical earlier boundary.
        gap = rows[:-1] + [row('xr_hud_predicted_display',60,10,21)]
        estimated = analyze(gap,0,100)
        self.assertEqual(estimated['earlier_wait_estimates'],1)
        self.assertEqual(estimated['worker_ready_at_estimated_wait'],1)
        self.assertEqual(analyze(gap+[row('openxr_wait_frame_cpu',38,1,0)],0,100)['earlier_wait_estimates'],0)
        with self.assertRaises(ValueError):
            analyze(rows+[rows[-1]],0,100)

        early = [item for item in rows if item['event']!='ordinary_submit_accepted_cpu']
        early.append(row('ordinary_submit_accepted_cpu',15,0,101))
        self.assertEqual(analyze(early,0,100)['joined'],0)
        early.append(row('xr_early_worker_take',32,0,21))
        early.extend([
            row('xr_early_offer',15,0,21),
            row('xr_early_waiting_capacity',29,0,21),
            row('xr_early_offer',31,0,22),
            row('xr_early_refused_occupied',31,0,22),
            row('xr_early_refused_capacity',101,0,23),
        ])
        result = analyze(early,0,100)
        self.assertEqual(result['joined'],1)
        self.assertEqual(result['early_transfers'],1)
        self.assertEqual(result['intervals_ms']['gpu_ready_to_wait_begin_ms']['p50'],17)
        self.assertEqual(result['intervals_ms']['bridge_enqueue_to_predicted_ms']['p50'],37)
        self.assertEqual(result['xr_early_offer'],2)
        self.assertEqual(result['xr_early_waiting_capacity'],1)
        self.assertEqual(result['xr_early_refused_occupied'],1)
        self.assertEqual(result['xr_early_refused_capacity'],0)
