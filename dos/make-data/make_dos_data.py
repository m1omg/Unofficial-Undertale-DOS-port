#!/usr/bin/env python3
"""Convert a player's UNDERTALE installation into data for DOS 6.24."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

# Converter imports must also work when the package folder is read-only.
sys.dont_write_bytecode = True

EXPECTED = {
    "GAME.DAT": "9bb9a536dc50ac8e7ba855074e33ef01711ea16304ed6c9fc4a5837548503f10",
    "GFX.DAT": "5d7ec580672681e948b289bcbee3ecea55a7293330989d17f3d237208de9e7d8",
    "MUSIC.DAT": "76edaf2c26b0bc2c98b42db3fc56b8cb8b0119a6cefb328b1429454b7fbd73d9",
    "MUSIC11.DAT": "560101b3695584f04da2d8837357f1bd7e414afdb0196dab43c1a3b1c234779b",
    "SFX.DAT": "5ab91c4406261cbca344a3e1d2117ac7f9df38babc33a991f83f04b39bb1c9e2",
}


def find_game(folder):
    for directory in (folder, folder / "assets"):
        if directory.is_dir():
            files = {p.name.lower(): p for p in directory.iterdir() if p.is_file()}
            for name in ("game.unx", "data.win"):
                if name in files:
                    return files[name], files.get("credits.txt")
    raise ValueError(f"Could not find game.unx or data.win in {folder} or its assets folder.")


def steam_paths():
    if os.name == "nt":
        programs = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
        return [programs / "Steam/steamapps/common/Undertale"]
    return [Path.home() / root / "steamapps/common/Undertale"
            for root in (".steam/steam", ".local/share/Steam")]


def output_files(out, names):
    existing = {}
    for path in out.iterdir():
        name = path.name.upper()
        if name in names:
            if name in existing or path.is_symlink() or not path.is_file():
                raise ValueError(f"Cannot safely replace {path}. Choose another output folder.")
            existing[name] = (path, path.stat())
    return existing


def approve_overwrite(existing):
    if existing:
        print("Existing files: " + ", ".join(str(path) for path, _ in existing.values()))
        try:
            answer = input("Replace these files if the five DAT hashes match? [y/N] ")
        except EOFError:
            answer = ""
        if answer.strip().lower() not in {"y", "yes"}:
            raise ValueError("Cancelled. Choose a fresh --out folder to build another set.")


def compare_hashes(work):
    identical = True
    for name, expected in EXPECTED.items():
        with (work / name).open("rb") as stream:
            actual = hashlib.file_digest(stream, "sha256").hexdigest()
        matched = actual == expected
        print(f"{name:11} {actual}  {'IDENTICAL' if matched else 'DIFFERS'}")
        if not matched:
            print(f"            expected {expected}")
            identical = False
    return identical


def publish(work, out, names, existing):
    if output_files(out, names) != existing:
        raise ValueError("Output files changed during conversion. Choose a fresh --out folder.")

    backups = {}
    created = []
    try:
        for name in names:
            if name in existing:
                old, _ = existing[name]
                backup = work / (name + ".bak")
                old.replace(backup)
                backups[old] = backup
            target = out / name
            # Reserve the name exclusively, including when a new file appears during the build.
            with target.open("xb"):
                created.append(target)
            (work / name).replace(target)
    except (OSError, KeyboardInterrupt):
        try:
            for target in reversed(created):
                target.unlink()
            for old, backup in backups.items():
                backup.replace(old)
        except OSError as exc:
            raise RecoveryError(f"Could not restore the output folder. Backups are in {work}.") from exc
        raise


class RecoveryError(RuntimeError):
    pass


def convert(source, credits, out):
    if not shutil.which("ffmpeg"):
        raise ValueError("Install FFmpeg and put ffmpeg on PATH (check with ffmpeg -version).")
    import build_dos

    names = [*EXPECTED, *(["CREDITS.TXT"] if credits else [])]
    out.mkdir(parents=True, exist_ok=True)
    work = out / ".make-dos-data-work"
    try:
        work.mkdir()
    except FileExistsError as exc:
        raise ValueError(f"{work} already exists. Wait for the other conversion or use a fresh "
                         "output folder. The work folder may contain recovery backups.") from exc
    cleanup = True
    try:
        existing = output_files(out, names)
        approve_overwrite(existing)
        print(f"Reading {source}", flush=True)
        build_dos.build_data(source, source.parent, work, work / "audio-cache")
        if credits:
            shutil.copyfile(credits, work / "CREDITS.TXT")
        else:
            print("WARNING: credits.txt is missing. Copy it from your own game for the ending.")
        identical = compare_hashes(work)
        if not identical:
            print("WARNING: The result differs from the verified Linux Steam 1.08 data. "
                  "This input and toolchain combination is unverified with DOS 6.24.")
            if existing:
                raise ValueError("Existing files were kept. Use a fresh --out folder for a comparison.")
        publish(work, out, names, existing)
    except RecoveryError:
        cleanup = False
        raise
    finally:
        if cleanup:
            shutil.rmtree(work)
    print(f"Files written to {out}")
    if identical:
        print("Copy the five DAT files and CREDITS.TXT (if present) next to UNDERTAL.EXE "
              "on your DOS PC or in the mounted DOSBox folder. Run PLAY.BAT.")
    else:
        print("The files are available for inspection. Use a matching build for verified play.")
    return 0 if identical else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, help="game installation or Linux assets folder")
    parser.add_argument("--out", type=Path, required=True, help="destination for generated data")
    args = parser.parse_args()
    if args.game is None:
        parser.error("Specify --game. Common Steam locations:\n  " +
                     "\n  ".join(str(path) for path in steam_paths()))
    try:
        folder = args.game.expanduser().resolve()
        out = args.out.expanduser().resolve()
        source, credits = find_game(folder)
        if out in (folder, source.parent.resolve()):
            raise ValueError("Choose an --out folder separate from your original game.")
        return convert(source, credits, out)
    except ModuleNotFoundError as exc:
        print(f"Missing Python module {exc.name}. Install NumPy and Pillow with this Python's pip.",
              file=sys.stderr)
    except subprocess.CalledProcessError as exc:
        if exc.stderr:
            print(exc.stderr.decode(errors="replace").strip(), file=sys.stderr)
        print(f"FFmpeg conversion failed (exit {exc.returncode}).", file=sys.stderr)
    except (AssertionError, IndexError, KeyError, struct.error) as exc:
        print(f"Could not convert this game archive. Check that it is a complete supported "
              f"UNDERTALE installation ({type(exc).__name__}: {exc}).", file=sys.stderr)
    except (OSError, ValueError, RecoveryError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
    except KeyboardInterrupt:
        print("Conversion interrupted.", file=sys.stderr)
        return 130
    return 2


if __name__ == "__main__":
    sys.exit(main())
