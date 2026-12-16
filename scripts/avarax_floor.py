"""Check the painted stripe at the Avarax door in 1/4-size Index mirror streams.

Run with one or more absolute stream prefixes from avarax_floor_hold or
avarax_floor_turn. Only compare runs at the same spawn and capture size.
Inspect the actual images too. A missing floor marking never flashes.
"""
import argparse
from pathlib import Path
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from viewer_flicker import load_mirror  # noqa: E402


def extend(a, axis, radius, op):
    """Extremum across one axis, replicating the edges of the crop."""
    pad = [(0, 0), (0, 0)]
    pad[axis] = (radius, radius)
    padded = np.pad(a, pad, mode="edge")
    out = a.copy()
    for i in range(2 * radius + 1):
        strip = padded[i:i + len(a)] if axis == 0 else padded[:, i:i + a.shape[1]]
        op(out, strip, out=out)
    return out


def bounds(a):
    # Allow for small edge motion between samples on the horizontal sweep.
    return tuple(extend(extend(a, 1, 5, op), 0, 2, op) for op in (np.minimum, np.maximum))


def flashes(samples):
    """Count pixels outside both adjacent frames' local range in the same direction."""
    window = []
    for i, (time, frame) in enumerate(samples):
        if window and np.array_equal(frame, window[-1][2]):
            continue  # The mirror can repeat one eye independently.
        window.append((i, time, frame, bounds(frame)))
        if len(window) < 3:
            continue
        prev, cur, nxt = window
        window.pop(0)
        if not 0 < nxt[1] - prev[1] <= .080:
            continue
        low = np.minimum(prev[3][0], nxt[3][0])
        high = np.maximum(prev[3][1], nxt[3][1])
        y = cur[2].astype(np.int16)
        yield cur[0], np.count_nonzero((y - high > 9) | (low - y > 9))


def held_view(prefix):
    """Median image per eye for a stationary hold at the door. Reject other mirror sizes."""
    left, right, times = load_mirror(prefix, mapped=True)
    if left.shape[1:] != (840, 756, 3) or right.shape != left.shape or len(times) < 21:
        raise ValueError("Need at least 21 frames of a 756 x 840 hold per eye")
    # Spread 21 samples across the middle 80% to avoid the start/end of the script.
    indices = np.linspace(len(times)//10, len(times)-1-len(times)//10, 21, dtype=int)
    return [np.median(eye[indices], axis=0).astype(np.uint8) for eye in (left, right)]


def changed_fraction(reference, candidate):
    """Fraction of pixels changing by more than eight levels on average over RGB."""
    difference = np.abs(reference.astype(np.int16) - candidate)
    return np.mean(difference.sum(axis=-1) > 24)


def compare_hold(reference, prefix):
    """Flag persistent losses that can look perfect to a flash counter."""
    for label, x, before, after in zip(("left", "right"), (200, 50), reference, held_view(prefix)):
        floor = np.s_[530:710, x:x+285]
        print(f"{prefix.name} {label} median change view={changed_fraction(before, after):.2%} "
              f"floor={changed_fraction(before[floor], after[floor]):.2%}")


def analyse(prefix):
    left, right, times = load_mirror(prefix, mapped=True)
    if left.shape[1:] != (840, 756, 3) or right.shape != left.shape:
        raise ValueError("Expected a 756 x 840 mirror image per eye")
    for label, eye, x in (("left", left, 200), ("right", right, 50)):
        samples = ((t, np.asarray(Image.fromarray(e[530:710, x:x+285]).convert("L")))
                   for t, e in zip(times, eye))
        counts = list(flashes(samples))
        if not counts:
            raise ValueError(f"No usable three-frame samples for {prefix} {label}")
        index, peak = max(counts, key=lambda p: p[1])
        large = sum(int(n > 300) for _, n in counts)
        print(f"{prefix.name} {label} large={large}/{len(counts)} peak={peak} frame={index}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path, nargs="+")
    parser.add_argument("--hold-reference", type=Path, help="Fixed head only. Compare median views to this baseline prefix.")
    args = parser.parse_args()
    reference = held_view(args.hold_reference) if args.hold_reference else None
    for path in args.prefix:
        analyse(path)
        if reference is not None:
            compare_hold(reference, path)
