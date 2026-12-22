#!/usr/bin/env python3
"""Summarize a DOS -ftlog window using game steps and completed screen updates."""

import argparse
from pathlib import Path


def summarize(lines, start, stop):
    clock = elapsed = steps = 0
    window_start = previous_end = None
    shown = []
    for line in lines:
        if not line.strip() or line.startswith("#"):
            continue
        frame, room, skipped, step, draw, present, post, period = map(int, line.split()[:8])
        if stop is not None and frame >= stop:
            break
        # A period ends at the *start* of this step. Measure from the end
        # of the preceding step through the last post-draw work in the window.
        clock += period
        displayed_at = clock + step + draw + present
        end = displayed_at + post
        if frame < start:
            previous_end = end
            continue
        if window_start is None:
            window_start = clock if previous_end is None else previous_end
        elapsed = end - window_start
        steps += 1
        if not skipped:
            shown.append(displayed_at)
    if len(shown) < 2 or elapsed <= 0:
        raise ValueError("Choose a longer window with at least two displayed frames")
    gaps = sorted(b - a for a, b in zip(shown, shown[1:]))
    return {
        "fps": len(shown) * 1000 / elapsed,
        "steps": steps * 1000 / elapsed,
        "p95": gaps[(95 * len(gaps) - 1) // 100],
        "worst": gaps[-1],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--start", type=int, default=1, help="first log frame to include")
    parser.add_argument("--stop", type=int, help="first log frame to exclude")
    args = parser.parse_args()
    try:
        with args.log.open(encoding="ascii") as lines:
            result = summarize(lines, args.start, args.stop)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print("{fps:.1f} displayed FPS, {steps:.1f} game steps/s, "
          "95th percentile gap {p95} ms, longest gap {worst} ms".format(**result))


if __name__ == "__main__":
    main()
