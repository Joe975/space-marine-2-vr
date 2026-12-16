"""Join bridge completion, mod handoff and successful OpenXR HUD projections.

With pair_submitted rows, pose_to_predicted_ms includes the age of the older
eye at submission plus the remaining time to OpenXR's predicted display.
Its sample count is independent of GPU fence joins. Compare it with
successful_hud_projections to check coverage before interpreting a run.
"""
import argparse
from bisect import bisect_left, bisect_right
import csv
import json
from math import isfinite
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from analyze_performance import distribution


EVENTS = {
    'ordinary_bridge_begin', 'ordinary_bridge_dispatch', 'ordinary_submit_accepted_cpu',
    'bridge_left_gpu', 'bridge_right_gpu', 'ordinary_bridge_worker_ready',
    'xr_hud_projection_wait', 'xr_hud_projection_done', 'xr_hud_predicted_display', 'xr_early_worker_take',
    'pair_submitted',
}
EARLY_DROPS = ('xr_early_expired', 'xr_early_invalidated', 'xr_early_replaced')
EARLY_ADMISSION = (
    'xr_early_offer', 'xr_early_waiting_capacity', 'xr_early_refused_capacity',
    'xr_early_refused_occupied', 'xr_early_refused_validation', 'xr_early_refused_transfer',
)


def predicted_pose_ages(submits, completions, predictions, start, end):
    """Estimate capture to predicted display, independent of bridge timing probes.

    OpenXrBackend records pair_submitted just after the three HUD timing rows.
    It carries pose age instead of a render ID. Accept only unique matches in
    both directions within 1 ms on the same thread, even at window edges.
    This is the runtime prediction, not a measurement of the panel.
    """
    for thread, pending in completions.items():
        samples = sorted(submits.get(thread, ()))
        stamps = [stamp for stamp, _ in samples]
        done = sorted(t for t, _ in pending)
        for t, render in pending:
            if not start <= t <= end or render not in predictions:
                continue
            i = bisect_left(stamps, t)
            if bisect_right(stamps, t+1) != i+1:
                continue
            stamp, age = samples[i]
            if bisect_right(done, stamp) - bisect_left(done, stamp-1) != 1:
                continue
            predicted, period = predictions[render]
            estimate = age + predicted - stamp
            if period > 0 and age >= 0 and isfinite(estimate) and estimate >= 0:
                yield estimate


def analyze(rows, start, end):
    events = defaultdict(dict)
    dispatches = {}
    all_waits = defaultdict(list)
    projection_threads = {}
    submits = defaultdict(list)
    completions = defaultdict(list)
    admission_counts = dict.fromkeys(EARLY_DROPS+EARLY_ADMISSION,0)
    for row in rows:
        name = row['event']
        if name not in EVENTS and name not in admission_counts and name!='openxr_wait_frame_cpu':
            continue
        stamp = float(row['qpc_start_ms'])
        # GPU work precedes the selected projection and its prediction may be later.
        if not start-250 <= stamp <= end+250:
            continue
        if name in admission_counts:
            admission_counts[name] += start <= stamp <= end
            continue
        if name=='openxr_wait_frame_cpu':
            all_waits[row['thread']].append(stamp)
            continue
        if name=='pair_submitted':
            submits[row['thread']].append((stamp, float(row['value'])))
            continue
        value = int(float(row['value']))
        duration = float(row['duration_ms'])
        if name == 'ordinary_bridge_dispatch':
            dispatches[stamp] = value
            continue
        if value in events[name]:
            raise ValueError(f'duplicate {name} for {value}')
        events[name][value] = stamp, duration
        if name=='xr_hud_projection_wait':
            projection_threads[value]=row['thread']
        if name=='xr_hud_projection_done':
            completions[row['thread']].append((stamp, value))
    for stamps in all_waits.values():
        stamps.sort()
    begins = events['ordinary_bridge_begin']
    accepted = events['ordinary_submit_accepted_cpu']
    projection = {render:value for render,value in events['xr_hud_projection_done'].items()
                  if start <= value[0] <= end}
    waits = events['xr_hud_projection_wait']
    predictions = events['xr_hud_predicted_display']
    polls = events['ordinary_bridge_worker_ready']
    early_transfers = events['xr_early_worker_take']
    left, right = events['bridge_left_gpu'], events['bridge_right_gpu']
    measures = defaultdict(list)
    ages = list(predicted_pose_ages(submits, completions, predictions, start, end))
    if ages:
        measures['pose_to_predicted_ms'] = ages
    counts = dict(joined=0, early_transfers=0, worker_observed=0, worker_one_period_early=0,
                  gpu_before_previous_wait_return=0, worker_before_previous_wait_return=0,
                  gpu_before_previous_wait_start=0, worker_before_previous_wait_start=0,
                  adjacent_hud_projections=0,
                  earlier_wait_estimates=0, gpu_ready_at_estimated_wait=0,
                  worker_ready_at_estimated_wait=0)
    previous = None
    for render in sorted(projection, key=lambda item: projection[item][0]):
        if render not in waits or render not in predictions:
            previous = None
            continue
        predicted, period = predictions[render]
        wait_begin, wait_ms = waits[render]
        thread = projection_threads[render]
        stamps = all_waits[thread]
        ordinal = bisect_left(stamps,wait_begin)
        if ordinal==len(stamps) or stamps[ordinal]!=wait_begin:
            ordinal = None
        current = predicted, wait_begin, wait_begin+wait_ms, projection[render][0], thread, ordinal
        dispatch = dispatches.get(begins[render][0]) if render in begins else None
        if dispatch in accepted and render in left and render in right:
            gpu_end = max(sum(left[render]), sum(right[render]))
            handoff = accepted[dispatch][0]
            worker = polls.get(render, (None, 0))[0]
            early = early_transfers.get(render)
            transfer = early[0] if early else handoff
            if handoff <= transfer+.1 and gpu_end <= transfer+.1 and transfer <= wait_begin+.1 and period>0:
                counts['joined'] += 1
                counts['early_transfers'] += early is not None
                measures['gpu_before_handoff_ms'].append(handoff-gpu_end)
                measures['handoff_to_wait_begin_ms'].append(wait_begin-handoff)
                measures['gpu_ready_to_wait_begin_ms'].append(wait_begin-gpu_end)
                measures['gpu_ready_to_predicted_ms'].append(predicted-gpu_end)
                measures['bridge_enqueue_to_predicted_ms'].append(predicted-begins[render][0])
                measures['projection_to_predicted_ms'].append(predicted-projection[render][0])
                measures['wait_return_to_predicted_ms'].append(predicted-current[2])
                measures['display_period_ms'].append(period)
                if worker is not None:
                    counts['worker_observed'] += 1
                    measures['worker_before_handoff_ms'].append(handoff-worker)
                    counts['worker_one_period_early'] += handoff-worker>=period
                # The trace must include both calls and every intervening wait on
                # this worker. Readiness overlapping a previous wait does not by
                # itself make the already-selected projection replaceable.
                if (previous and predicted>previous[0] and previous[4]==thread and
                        previous[5] is not None and ordinal==previous[5]+1):
                    counts['adjacent_hud_projections'] += 1
                    for kind, ready in (('gpu',gpu_end), ('worker',worker)):
                        if ready is not None:
                            counts[f'{kind}_before_previous_wait_start'] += ready<=previous[1]
                            counts[f'{kind}_before_previous_wait_return'] += ready<=previous[2]
                    # If the runtime skipped at least one period between predictions, use
                    # this projection's wait phase one period earlier as a hypothetical
                    # boundary. The previous transfer must already have exited by then.
                    earlier_wait = wait_begin-period
                    if predicted-previous[0]>=1.5*period and previous[3]<=earlier_wait:
                        counts['earlier_wait_estimates'] += 1
                        counts['gpu_ready_at_estimated_wait'] += gpu_end<=earlier_wait
                        counts['worker_ready_at_estimated_wait'] += worker is not None and worker<=earlier_wait
        previous = current
    return {**counts, **admission_counts, 'successful_hud_projections':len(projection),
            'intervals_ms':{key:distribution(values) for key,values in measures.items()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--start', type=float, required=True, help='start QPC in milliseconds')
    parser.add_argument('--end', type=float, required=True, help='end QPC in milliseconds')
    args = parser.parse_args()
    if args.end<=args.start:
        parser.error('end must follow start')
    with args.trace.open(newline='',encoding='utf-8-sig') as stream:
        print(json.dumps(analyze(csv.DictReader(stream),args.start,args.end),indent=2))


if __name__=='__main__':
    main()
