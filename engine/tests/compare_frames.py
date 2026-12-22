#!/usr/bin/env python3
"""Compare two SDL runtimes with private DAT files and fresh, disposable saves."""

import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


def run(executable, data, frames, options, group=None):
    with TemporaryDirectory(prefix="ut-frames-") as directory:
        work = Path(directory)
        command = [
            executable, "-data", data, "-save", work, "-headless", "-nosound",
            "-fast", "-seed", "7", "-frames", str(frames), "-fhash", "1",
            "-statedump", "1", *options,
        ]
        if group is not None:
            keys = work / "keys.txt"
            keys.write_text("".join(f"{n} z 1\n{n + 2} z 0\n" for n in range(1000, 1100, 30)))
            command.extend([
                "-input", keys, "-warp", "room_battle", "960",
                "-pinvar", f"battlegroup={group}@900-{frames}", "-pinvar", "at=200",
            ])
        result = subprocess.run(command, cwd=work, capture_output=True, timeout=120)
        if result.returncode or b"SELFCHECK:" in result.stderr:
            raise SystemExit(f"{executable} failed in group {group} (exit {result.returncode})")
        lines = [line for line in result.stderr.splitlines() if line.startswith((b"FH ", b"STATE "))]
        if len(lines) != 2 * frames:
            raise SystemExit(f"{executable} returned incomplete hashes in group {group}")
        if group is not None and b"room 306 " not in lines[2 * 960 + 1]:
            raise SystemExit(f"{executable} did not enter the battle room")
        return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("data", type=Path, help="directory with the five verified DOS data files")
    args = parser.parse_args()
    data = args.data.resolve()
    reference, candidate = args.reference.resolve(), args.candidate.resolve()
    subprocess.run([candidate, "-data", data, "-checkdata"], check=True, stdout=subprocess.DEVNULL)
    fast = ["-profile", "fast"]
    reduced = [*fast, "-lite", "-stilltext", "1", "-fasttext", "1"]
    walk = [
        *reduced, "-mode", "13h", "-386flowey", "-snowlite",
        "-input", Path(__file__).resolve().with_name("MOVE.TXT"),
        "-warp", "room_tundra_town", "510",
    ]
    for label, group, frames, options in [
        ("startup", None, 120, fast),
        ("Snowdin walking", None, 900, walk),
        ("rotated sprites", 135, 1400, fast),
        ("tunnel", 255, 1900, fast),
        ("reduced scenery", 255, 1900, reduced),
        ("checkerboard", 256, 1800, fast),
        ("blended walls", 256, 1800, ["-profile", "medium"]),
        ("320x200", 255, 1800, [*fast, "-mode", "13h"]),
    ]:
        before = run(reference, data, frames, options, group)
        after = run(candidate, data, frames, options, group)
        for i, (a, b) in enumerate(zip(before, after)):
            if a != b:
                kind = "state" if i % 2 else "picture"
                raise SystemExit(f"{label} differs at frame {i // 2} ({kind})")
        print(f"{label} matched for {frames} frames")


if __name__ == "__main__":
    main()
