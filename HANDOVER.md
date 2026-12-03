# Handover: Unofficial UNDERTALE DOS port (for Claude Code on the web)

Written 2026-12-03 at the end of a local Claude Code session. Read all of this before changing anything.

## What this project is
An MS-DOS runtime for UNDERTALE for 386/486-era PCs (VGA, optional Sound Blaster). UNDERTALE is a
GameMaker:Studio 1.4 game. The engine is written in C and built with DJGPP: a bytecode VM, renderer,
mixer and DOS hardware layer. A Python converter turns the **player's own** copy of the game
(`game.unx` / `data.win` + the music .ogg files) into GAME.DAT, GFX.DAT, SFX.DAT, MUSIC.DAT and MUSIC11.DAT.

Model: "bring your own data". **Never commit or upload anything from the game:** no DAT files, no
data.win/game.unx, no music, no CREDITS.TXT, no decompiled scripts, no screenshots of game assets. This repo
is public. All rights to UNDERTALE belong to Toby Fox; GPL-3.0 covers only the engine.

## What is in this repo now
- `dos/`: the 6.24 package. UNDERTAL.EXE (needs a 387/486DX), UTNOFPU.EXE (software FPU, for 386 without a
  387), SAVECONV.EXE, PLAY.BAT, SETUP.BAT, README.TXT (the user manual and full change log), HOW-TO-PLAY.TXT,
  THIRD-PARTY.TXT, licenses/.
- `dos/make-data/`: the converter (make_dos_data.py front end, build_dos.py, codegen.py, export_*.py,
  gmdata.py, disasm.py, opcodes.py, mus11.py), the GUI/CLI installer `ut_dos_installer.py`, and the
  PyInstaller build/test scripts (`build_installer.sh`, `test_installer.sh`). The build scripts expect a
  local layout (`venv-linux-624`, `pbs-python`, `deps/ffmpeg-*`, a Wine prefix); they do not work in the
  cloud as-is.
- Release **v6.24** (GitHub Releases): Windows and Linux installers (PyInstaller one-file, FFmpeg bundled),
  the package zip and SHA256SUMS.txt.

- `engine/`: the engine's C source (`src/`, which builds 6.24), the low-res fonts (`fonts/`), work notes
  (NOTES_623.md, NOTES_624.md) and `engine/README.md` (build instructions). `make sdl` works anywhere with
  gcc and SDL2. The DOS build needs DJGPP, which a web session must install itself.

## What is NOT in this repo
- The DJGPP cross-compiler (gcc 12.2) and CWSDPMI, the low-res font sources (`fonts/*.txt`, `mkfont.py`),
  the test scripts (`hc.sh`: 591 battles and rooms compared with the previous version; `lchk.sh`: Flowey
  fight state; `souls.sh` / `rig.sh`: PCem 386DX-40 benchmarks) and the development notes
  (NOTES_623.md, NOTES_624.md). All of these are on the user's PC only.
- No game data, so nothing that runs the game can be tested in the cloud.

## Verified data (Linux Steam UNDERTALE 1.08 input; 6.22, 6.23 and 6.24 use the same data)
| File | SHA-256 |
|---|---|
| GAME.DAT | 9bb9a536dc50ac8e7ba855074e33ef01711ea16304ed6c9fc4a5837548503f10 |
| GFX.DAT | 5d7ec580672681e948b289bcbee3ecea55a7293330989d17f3d237208de9e7d8 |
| MUSIC.DAT | 76edaf2c26b0bc2c98b42db3fc56b8cb8b0119a6cefb328b1429454b7fbd73d9 |
| MUSIC11.DAT | 560101b3695584f04da2d8837357f1bd7e414afdb0196dab43c1a3b1c234779b |
| SFX.DAT | 5ab91c4406261cbca344a3e1d2117ac7f9df38babc33a991f83f04b39bb1c9e2 |

The EXE and GAME.DAT must match (the converter's code generator and the VM share the opcode set).
Exact output depends on the tools: FFmpeg 7.0.2 (Linux) or 7.1.1 (Windows) give identical files, while FFmpeg 9.1
changes 30 bytes. GFX.DAT needs zlib-ng level 9. The installer refuses to install when the hashes differ.

## How the v6.24 installers were built (on the user's PC)
- Linux: python-build-standalone CPython **3.12.16** (3.13.5's Tk crashed with an xcb assertion; 3.13.12's
  libpython asks for an executable stack, which new glibc refuses), numpy 2.5.5, pillow 13.0.0,
  zlib-ng 1.1.0, PyInstaller 6.22.3, FFmpeg 7.0.2 static. The result needs glibc >= 2.14.
- Windows: built under Wine with CPython 3.12.10, numpy 1.26.4 (numpy 2.x crashes under Wine), the same
  pillow, zlib-ng and PyInstaller, and FFmpeg 7.1.1 essentials.
- Tests passed with both: a fresh install gave all five files IDENTICAL, an overwrite was refused without
  approval, and saves were kept. The Linux GUI was checked on Xvfb. The Windows GUI window has not been
  opened (only `--cli` was run).

## 6.24 in short (details in dos/README.TXT)
New proportional speech-bubble font for the 320x240 battle screens. On a 386, faster soul segments of the
last Flowey fight in Plain mode (gloves still 2.7 fps: the slowest part left) and faster battle bullets
(draw_self_border in C). F1 menu cycling fixes. About 30 KB more free memory on 8 MB PCs (big tables are
allocated at first use).

## The user's standing wishes
- Lossy speed-ups only in optional modes (Plain Flowey fight, Scenery: Reduced). The default must play
  exactly like the original. The "Low" mode was rejected.
- The whole game should run on a 386 (8 MB, no 387 with UTNOFPU). A 486 is already smooth.
- Each new build is added next to the old ones. Never change older released builds.
- Tests run silently (no sound) and headless. Don't wake the user's screen.
- The user is often asleep while work runs: don't stop to ask questions then. Pick sensible defaults and report.
- Keep the user's email and personal details out of anything public.

## Open ideas / to-do
1. (Done 2026-12-03: engine source in `engine/`.)
2. **Clean-room rebuild: follow CLEANROOM.md** (roles, the inventory of 67 rewritten scripts, specs, tests, speed
   comparison against 6.24). Background: a "cleaner" engine: about a dozen game scripts were rewritten in C (natives*.c) while reading the
   decompiled code, and the HUD font was made by shrinking the game's font. Both could be replaced with
   independent versions. A full clean-room rewrite of the game logic would be a huge job.
3. 386 speed: the gloves segment (2.7 fps) and per-bullet scripts in battles.
4. Open the Windows installer's window on real Windows and try a GOG or Windows `data.win` input.
