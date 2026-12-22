# Handover: Unofficial UNDERTALE DOS port (for Claude Code on the web)

Written 2026-12-03 at the end of a local Claude Code session; updated 2026-12-05 for 6.25 (the clean-room engine).
Read all of this before changing anything.

## What this project is
An MS-DOS runtime for UNDERTALE for 386/486-era PCs (VGA, optional Sound Blaster). UNDERTALE is a
GameMaker:Studio 1.4 game. The engine is written in C and built with DJGPP: a bytecode VM, renderer,
mixer and DOS hardware layer. A Python converter turns the **player's own** copy of the game
(`game.unx` / `data.win` + the music .ogg files) into GAME.DAT, GFX.DAT, SFX.DAT, MUSIC.DAT and MUSIC11.DAT.

Model: "bring your own data". **Never commit or upload anything from the game:** no DAT files, no
data.win/game.unx, no music, no CREDITS.TXT, no decompiled scripts, no screenshots of game assets. This repo
is public. All rights to UNDERTALE belong to Toby Fox; GPL-3.0 covers only the engine.

## 6.47 (2026-12-22)

The release includes the optimized 8 MB engine and the experimental 4 MB
build. See [measurements and verification](engine/NOTES_386.md). The data
and save formats are unchanged. The older version summaries below describe
the builds at the time of each release.

- `make -C engine/src dos-package OUT=../out` builds both standard programs,
  both compact programs, the save converter and the combined PLAY4 launcher.
  The files under `engine/out/4MB/` use standalone names.
- `dos/` and both installers use `PLAY.BAT` for the standard programs.
  `PLAY4.BAT` selects `UT4FPU.EXE` or `UT4NOFPU.EXE`. All four share data
  and saves. The compact pair relies on CWSDPMI paging. Check the keyboard
  and sound interrupt code after changing DJGPP versions or options.
- Both installers use the 6.46.1 bundles with the updated main script and
  ten DOS files. The converter, Python dependencies and FFmpeg are unchanged.
  See [installer update instructions](dos/make-data/installer-update/README.md).

## Repository layout at 6.25
- `dos/`: the 6.25 package. UNDERTAL.EXE (needs a 387/486DX), UTNOFPU.EXE (software FPU, for 386 without a
  387), SAVECONV.EXE, PLAY.BAT, SETUP.BAT, README.TXT (the user manual and full change log), HOW-TO-PLAY.TXT,
  THIRD-PARTY.TXT, licenses/.
- `dos/make-data/`: the converter (make_dos_data.py front end, build_dos.py, codegen.py, export_*.py,
  gmdata.py, disasm.py, opcodes.py, mus11.py), the GUI/CLI installer `ut_dos_installer.py` (+ installer_win.py),
  its PyInstaller build/test scripts (`build_installer.sh`, `build_linux.sh`, `build_windows.sh`,
  `test_installer.sh`, `test_installer.py`; they expect the user's PC layout: `venv-linux-624`, `pbs-python`,
  `deps/ffmpeg-*`, a Wine prefix) and `installer-update/` (see below). Added 2026-12-05 from the user's upload.
  This ut_dos_installer.py compiles to the 6.24 installer's code exactly except its line numbers: the source that
  built 6.24's installers had a slightly different line layout.
- Release **v6.25** (GitHub Releases): Windows and Linux installers, the package zip, SHA256SUMS.txt. The
  installers are 6.24's with the seven DOS files and the version line swapped (`dos/make-data/installer-update`:
  every other byte is 6.24's: Python, NumPy, Pillow, zlib-ng, FFmpeg, so the data come out the same). Repacking
  6.24's installers with 6.24's files gives them back byte for byte. The Linux one was run here (help, a run
  without game data); the Windows one was checked byte by byte, not run.
- Release **v6.24**: Windows and Linux installers (PyInstaller one-file, FFmpeg bundled), the package zip.

- `engine/`: the engine's C source (`src/`, which builds 6.25: the clean-room engine, see NOTES_625.md), the
  low-res fonts (`fonts/`), work notes (NOTES_623.md, NOTES_624.md: 6.24's old engine, NOTES_625.md) and
  `engine/README.md` (build instructions). `make sdl` works anywhere with gcc and SDL2. The DOS build needs
  DJGPP gcc 12.2 (andrewwutw/build-djgpp v3.4, djgpp-linux64-gcc1220) and CWSDPMI 7b: a web session installs
  them itself (about 80 MB; with them 6.24's DOS programs came out byte-identical to the release).
  Releases are built from THIS `engine/src`: it is the clean-room repo's engine plus session A's
  datacheck.c/h (6.26: -checkdata, SETUP's "Check the game files" and its test hooks). To take B's work, apply
  the clean repo's `git diff OLD NEW -- engine/src` here (6.30-6.32 did), then `make dos OUT=dir` and
  `make dos-nofpu OUT=dir` (engine/tools links to the toolchain). A build of the clean repo alone lacks the
  data check (6.32's first build did; caught before release).

## What is NOT in this repo
- The DJGPP cross-compiler and CWSDPMI (download them, above), and the installers' build environments.
- The test scripts: `hc.sh` (every battle and room compared with another build), `lchk.sh` (the Flowey fight's
  state), `measure.sh` (speed in instruction counts) and their inputs are in the private repo
  undertale-dos-port-fullbin (`tests/`, `cleanroom/tests-additions/`), with the game data (`game/`).
  `souls.sh` / `rig.sh` (PCem 386DX-40 benchmarks) and the development notes of 6.22-6.24 are on the user's
  PC only.
- No game data.

## Verified data (Linux Steam UNDERTALE 1.08 input; 6.22 to 6.25 use the same data)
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
  zlib-ng 1.1.0, PyInstaller 6.22.3, FFmpeg 7.0.2 static. **PyInstaller also copied three of the build PC's own
  libraries into it**: libz.so.1 compiled for AVX-512 (AVX-512 inside deflate() and inflate() themselves) and
  libstdc++.so.6 / libgcc_s.so.1 compiled for AVX2 and needing glibc 2.38. So every Linux installer from 6.24 to
  6.46 died at start ("Illegal instruction") on CPUs without AVX-512 (most PCs: every Ryzen before the 7000 series,
  most Intel desktops) and could fail on glibc < 2.38. Every test ran on AVX-512 machines (the build PC, the cloud
  sessions' Xeons), so nothing caught it until the user's PC (2026-12-11). Fixed in 6.46.1 (below); the real
  needs are now an x86-64-v2 CPU (SSE4.2: numpy 2.5.5's baseline) and glibc 2.27 (numpy's and Pillow's wheels).
- Windows: built under Wine with CPython 3.12.10, numpy 1.26.4 (numpy 2.x crashes under Wine), the same
  pillow, zlib-ng and PyInstaller, and FFmpeg 7.1.1 essentials.
- Tests passed with both: a fresh install gave all five files IDENTICAL, an overwrite was refused without
  approval, and saves were kept. The Linux GUI was checked on Xvfb. The Windows GUI window has not been
  opened (only `--cli` was run).


## 6.46.1 in short
The Linux installer fixed (2026-12-11, session A); the game, the DOS programs, the data, the Windows installer and the
package zip are 6.46's.
- The user's PC (no AVX-512) could not open the 6.46 Linux installer: "Illegal instruction" in the bundled libz.so.1
  (cause: "How the v6.24 installers were built", above). Every release since 6.25 repacked that bundle unchanged.
- Fix (installer-update/repack_libs.py on 6.46's bundle): libz.so.1 replaced by Ubuntu 24.04's (zlib1g
  1:1.3.dfsg-3.1ubuntu2.3: plain x86-64, glibc 2.14, no SSE4/AVX); libstdc++.so.6 and libgcc_s.so.1 dropped, so
  the system's are used (numpy and libavif need GLIBCXX_3.4.21 / CXXABI_1.3.9: GCC 5 or newer). Every other byte
  is 6.46's.
- Checks, with the installer's inner process run under QEMU user mode (installer-update/cpucheck.sh):
  - 6.46 crashes on EPYC-Rome (AMD Zen 2) and Nehalem, and on QEMU's "max" model (TCG has no AVX-512). 6.46.1
    starts, opens its window (Xvfb; the full widget tree) and its --check passes on EPYC-Rome and Nehalem.
  - installer-update/selftest.py, run in a test copy of the installer in place of its main script, on the real
    Xeon (AVX-512; also limited to AVX2 and to SSE4.2 with NPY_DISABLE_CPU_FEATURES) and on emulated Zen 2 and
    Nehalem: GAME.DAT's PALT colour map (65536 nearest colours in Oklab, i.e. pow and cbrt) recomputes
    identical; all 6550 graphics of GFX.DAT recompress to the same bytes (zlib-ng level 9); a synthetic palette
    (k-means) and quantization give one hash everywhere. numpy's AVX-512 pow/cbrt (SVML) differ from libm's in
    the last bit (the raw Oklab hashes differ), but nothing written to the DAT files changes. (QEMU 8.2's AVX2
    emulation miscounted one np.unique of 200000 values; the real CPU on numpy's AVX2 path counts right.)
  - FFmpeg 7.0.2 (bundled): the music path (OGG to 22050 Hz IMA ADPCM) and WAV input give the same bytes on every
    CPU tried (Xeon, Zen 2, Haswell, Sandy Bridge, Nehalem, qemu64). OGG input to 8-bit PCM (the sound-effect
    path) does not: Sandy Bridge (AVX) and Nehalem/qemu64 (no AVX) each give other bytes than AVX2/FMA3 CPUs
    (swresample's float kernels). That matters only if UNDERTALE's embedded sound effects are OGG (to-do 9).
  - qemu64 (no SSE4.1): the installer starts and --check passes, but numpy 2.5.5 is built for x86-64-v2
    ("baseline(X86_V2)") and dies on pinsrq when imported, so converting needs SSE4.2 (to-do 8).
  - Windows installer: no Wine DLLs in it; its numpy 1.26.4, Pillow 13.0.0 and zlib-ng 1.1.0 binaries are
    byte-identical to PyPI's wheels (so are the Linux one's: numpy 2.5.5, Pillow 13.0.0, zlib-ng 1.1.0); its
    AVX-512 code (OpenBLAS, FFmpeg, numpy, Pillow, OpenSSL) is upstream's, behind run-time CPU checks.
- The Linux installer now needs: x86-64 with SSE4.2; glibc 2.27 (Ubuntu 18.04, Debian 10, Mint 19, RHEL 8 or
  newer); the system's libstdc++ and zlib (always there on a desktop).

## 6.46 in short
B's round 15 (clean adec8a1..e626f8c) on adec8a1 (6.45), the last round for now: at the user's request the work is
paused after 6.46 (what comes next is in the to-do list below).
- Exact (the default game and the 386 options): 1b52691, spec 082: the uniform wall bands' rows in a function of their
  own (wall_uni_row: the 386 keeps its state in registers), and in the step-2 dot loop a hole tries level 1 at once.
  a69c5c8, spec 091's afterimage Draw: unclipped dithered blits walked by runs in source columns, each run's first dot
  found by arithmetic (~13 instructions a run on the 386 instead of ~35), rows without dots stepped over, blits with no
  dots (alpha below 1/16) skipped. 934e4dc, specs 090 and 082 without a 387: obj_roundedge's strip loop and
  asriel_wall's tests and columns in integers where the values are whole (always in this fight: part 40, wp 20, x, 320);
  the 387 program byte-identical. e626f8c, spec 091's stars: isc_sincos_deg's values kept by |rot|'s bits (64 entries,
  1.5 KB, no-FPU only; the table holds |rot|'s values, stored before the sign is applied). e3bdf93: hsvfast.h's comment.
- Not done: Asriel's walls' "two rows a pass" (the 386 dot loops have no register to spare; band-rows copied from two
  rows up were +28 ms); the rest of asr255d (obj_asriel_body's Draw in the VM 13.6 / 19.6 ms, the writer 4.3 / 8.5);
  asf256's stars (atan2, sqrt, sin and cos each a frame, ~6.7 ms, values that do not repeat; a faster sqrt and skipping
  the step's two divisions by 20 at distances of 21 or more, ~0.5 ms each, not checked yet); Glyde (~3.7 ms a frame
  rebuilding blend tables for ~4 new alphas a frame).
Harness, ms a frame (387 / no FPU), 6.45 -> 6.46:
- 386 options: asr255 65 -> 63 / 83 -> 78, asf256 96 -> 96 / 124 -> 122, muf56 43 -> 43 / 56 -> 55, nap20t 24 -> 24 / 39
  -> 38; unchanged within ~1 ms: gly135 159 / 182, mem85 35 / 69, rip90 36 / 64, sans95 56 / 88, undx92 43 / 54, mex81
  48 / 71, neo94 45 / 51, asg100 63 / 84, vul77 31 / 41, bara49 25 / 32, bara76 25 / 32, mtq48 24 / 30, pyr78 24 / 30,
  dust24 33 / 40, tor22 28 / 33, nap20b 23 / 28.
- Default options: asr255d 186 -> 164 / 214 -> 185; unchanged: asf256d 90 / 101, asg100d 66 / 127, dust24d 55 / 70,
  rip90d 33 / 60, sans95d 34 / 42.
Checks against 6.45's engine (run_646.sh, e626f8c against adec8a1):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: 592/592 identical, pictures and states (round 15 has no Reduced cut).
- 15 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94, 77 and 48; 1400-2600 frames): default
  identical; portable (the last ten) identical; with the 386 options and the state switches identical too, pictures and
  states.
- The public tree's DOS programs are the timed build (dos646_e626f8c): fixed.h, gfx.c, hsvfast.h and natives.c as
  clean's (main.c unchanged this round); SAVECONV.EXE unchanged; its Linux build against clean e626f8c: hc 592/592
  identical.
- No x87 in the no-FPU assembly (36 files); the image's 98 x87-looking bytes are data in .text; the same 213 library
  members as 6.45.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.45 against 6.46, -fhash 1 over the whole run):
  all 23 windows identical in both programs, every frame: in the default game asr255d, asf256d, sans95d, gly135d,
  mex81d, muf56d, mem85d, undx92d, rip90d, neo94d, bara49d, bara76d, mtq48d, pyr78d and vul77d; with the 386 options
  sans95, gly135, mem85, rip90, neo94, muf56, mex81 and undx92.
- 8 MB (DOSBox memsize=8): UTNOFPU at game start 1996 KB free in every window, with the 386 options and without (as
  6.45); UNDERTAL 2252 (as 6.45); after 3 frames 1868 / 2124 (6.45: 1868 / 2188). All 17 windows run to the end with no
  errors; without -debug within 0.3 ms of the 16 MB times except asf256 +1.4 and asf256d +1.0 (the memory guard giving
  back caches) and neo94 -0.7 (the 16 MB run's layout step). With -debug the memory guard: asf256 10 times, 492 KB
  (6.45: 10, 499); asf256d 8 times, 443 KB (11, 487); asr255 twice, 87 KB (2, 87); asr255d twice, 128 KB (2, 130); pyr78
  once, 8 KB (1, 8); free at the end asf256 28 KB (24), asf256d 8 (0), asr255d 268 (272).
- asg100 +0.9 and gly135 +0.8 ms with a 387 and neo94 +0.6 without in the timing runs, all of it step time: with -ftlog
  both builds give the same (asg100 62.31 / 62.30, gly135 158.13 / 158.14 ms) or 6.46 is faster (neo94 51.82 / 50.63),
  the build layout; bara76 -0.9 without a 387 is 6.45's layout step there gone again.

## 6.45 in short
B's round 14 (clean a1420d0..adec8a1) on a1420d0 (6.44). For round 15, the last for now at the user's request (then 6.46
and a pause), B works on Asriel's walls' remaining ~106 ms and the rest of asr255d, asf256's no-FPU gap and Glyde. The
memory floor is UTNOFPU 1996 KB at 8 MB's game start, with and without the 386 options.
- Exact (the default game and the 386 options): f6804b5, blits at any scale set up without doubles (geo_scl_b: a 2^-40
  value, a 64-bit reciprocal and margins against the double code's rounding; GEOM_CHECK over every battle and the long
  battles: 0 mismatches), the alpha and the whole turn from the bits. 795491c, the turned boxes' 8 corner products for
  whole origins in 64 x 32 bits (mul_k24, with a SELFCHECK), a second RotProd table for swarms. b561f8a,
  make_color_hsv's hue part in fixed point without a 387, the s and v part kept (hsvfast.h; 260 M calls compared: 0
  differences). 8d931d0, Asriel's walls in the default game: holes filled a level at a time, the dots of rows with a
  fixed step (alpha 1/2's checkerboard) walked by that step, each level's coverage of a band classed once, source-row
  pointers kept; the dithered runs (the afterimages) in their own walker.
- Memory: aa1c347, rot_px_w's near-whole tables (80 KB of BSS) made at the first turned blit for the target's size;
  adec8a1, the collisions' RotProd table (21 KB, no-FPU) made at its first use. UTNOFPU at 8 MB's game start: 1996 KB
  with and without the 386 options (6.44: 1868 with them, 1932 without). A read the fallbacks: without the memory the
  near-whole tables leave the blit to the double code, and RotProd uses one set for all instances (the same products,
  made again more often).
- Not done: asf256's no-FPU gap (step events +6.8, collisions +5.4, motion +3.3, the stars' turned set-ups +7.6,
  instance draw +3.8 ms); asg100d's embers (soft float throughout, ~2 ms within reach); the walls' remaining ~106 ms
  (~34 instructions of set-up a band-row, 9 a dot, the hole passes); walking the walls band by band was slower (GCC
  spilled the row state on the 386).
Harness, ms a frame (387 / no FPU), 6.44 -> 6.45:
- 386 options: asr255 73 -> 65 / 93 -> 83, gly135 158 -> 158 / 189 -> 182, asf256 95 -> 95 / 128 -> 124, mex81 48 -> 48
  / 74 -> 71, asg100 62 -> 62 / 85 -> 84, neo94 45 -> 45 / 52 -> 51, vul77 31 -> 31 / 41 -> 41; unchanged within ~1 ms:
  mem85 35 / 69, rip90 36 / 64, sans95 56 / 88, undx92 43 / 54, muf56 42 / 56, bara49 25 / 32, bara76 25 / 33, mtq48 24
  / 30, pyr78 24 / 30, dust24 33 / 40, tor22 28 / 33, nap20t 25 / 39, nap20b 23 / 28.
- Default options: asr255d 324 -> 186 / 361 -> 214, asg100d 66 -> 66 / 141 -> 127; unchanged: asf256d 91 / 101, dust24d
  55 / 70, rip90d 33 / 60, sans95d 34 / 42.
Checks against 6.44's engine (run_645.sh, adec8a1 against a1420d0):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: 592/592 identical, pictures and states (round 14 has no Reduced cut).
- 15 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94, 77 and 48; 1400-2600 frames): default
  identical; portable (the last ten) identical; with the 386 options and the state switches identical too, pictures and
  states.
- The public tree's DOS programs are the timed build (dos645_adec8a1): bi_core.c, collide.c, gfx.c and the new hsvfast.h
  as clean's (main.c unchanged this round); SAVECONV.EXE unchanged; its Linux build against clean adec8a1: hc 592/592
  identical.
- No x87 in the no-FPU assembly (36 files); the image's 124 x87-looking bytes are data in .text (bvars.o 26, pm_pow's
  constants 22, natives_init's tables 17, ...) and DJGPP's exception module; the same 213 library members as 6.44.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.44 against 6.45, -fhash 1 over the whole run):
  all 23 windows identical in both programs, every frame: in the default game asr255d, asf256d, sans95d, gly135d,
  mex81d, muf56d, mem85d, undx92d, rip90d, neo94d, bara49d, bara76d, mtq48d, pyr78d and vul77d; with the 386 options
  sans95, gly135, mem85, rip90, neo94, muf56, mex81 and undx92.
- 8 MB (DOSBox memsize=8): UTNOFPU at game start 1996 KB free in every window, with the 386 options and without (6.44:
  1868 with them, 1932 without); UNDERTAL 2252 (as 6.44); after 3 frames 1868 / 2188. All 17 windows run to the end with
  no errors; without -debug within 0.2 ms of the 16 MB times except asf256d +1.0 (the memory guard gives back caches
  more often: 11 times, 487 KB; 6.44 10, 431) and bara76 -0.9 (the 16 MB run's layout step). With -debug the memory
  guard: asf256 10 times, 499 KB (6.44: 11, 538); asr255 twice, 87 KB (3, 155); asr255d twice, 130 KB (2, 285); pyr78
  once, 8 KB (1, 93); vul77 none (once, 75 KB); free at the end asf256 24 KB (8), asf256d 0 (0), asr255d 272 (140).
- bara76 +0.9 ms without a 387 in the timing runs, all of it step time: with -ftlog both builds give the same (32.08 /
  32.15 ms), the build layout; sans95d -0.9 with a 387 is 6.44's layout step there (+1.0) gone again.

## 6.44 in short
B's round 13 (clean 896d262..a1420d0) on 896d262 (6.43). For round 14, B first wins back the 64 KB lost at 8 MB's game
start with the 386 options (see Memory), then profiles again and works on Glyde (gly135), Asriel's final form (asf256),
Asgore's no-FPU gap in the default game (asg100d: 66 / 141) and Asriel's walls in the default game by runs (asr255d).
- Exact (the default game and the 386 options): 1771ec2, a turned blit's row columns from a quotient and remainder
  carried from row to row instead of the column search. 48eab4c, transforms also kept by their numbers: a second
  64-entry table (2 ways a set, by the five values' bits) looked at where the instance's set misses; an entry is a
  function of those values alone. e6f9181, spec 103: obj_glydeshot's Draw in C (the same doubles; the alphas of each
  whole siner made once; without a 387 the scale's +0.05 steps from a memo; the VM's when siner, aa or global.turntimer
  is not a number). a4a2a7a: a picture too big to keep is marked and walked at once (none in any timing window).
  a1420d0: magnified turned blits walked by spans (Glyde's big shot: its 12 x 12 image at 10x and 13.5x), and the 8.24
  walks' shift a constant.
- A read the code: the handler against the byte code (order, operands, the builtin's colour and image arguments; a
  second instance_destroy on a marked instance does nothing in inst_destroy), the transform copies (RotXf has no
  pointers; the box cache keeps its own key), the too-big mark (only ever a plain walk).
- Memory (A's 8 MB runs, public build): with the 386 options game start is 1868 KB free in every window (896d262: 1932;
  without the options still 1932): round 13's growth (program +12.8 KB and its tables) crossed one 64 KB step on top of
  what -lite allocates at start. No errors, times as at 16 MB, the memory guard working harder (asf256 11 times / 538
  KB, was 8 / 508; vul77 once / 75 KB, was none). A released it so and made winning the 64 KB back round 14's first
  item.
- Not done: the per-blit set-up itself (~1600 instructions a blit with a 387, ~3200 without, spread over twenty-odd
  small steps). B's asr255d profile: ~181 ms a frame is Asriel's walls (80 held strips drawn in one pass, ~23
  instructions a pixel over ~77k pixels), the afterimages ~105 ms; the 386 options bring these to ~31 and ~16 ms.
Harness, ms a frame (387 / no FPU), 6.43 -> 6.44:
- 386 options: gly135 181 -> 158 / 220 -> 189, asf256 97 -> 95 / 130 -> 128, mex81 49 -> 48 / 76 -> 74, sans95 57 -> 56
  / 88 -> 88, undx92 44 -> 43 / 55 -> 54; unchanged within ~1 ms: asr255 73 / 93, mem85 35 / 69, rip90 36 / 64, neo94 45
  / 52, muf56 42 / 56, bara49 25 / 32, bara76 25 / 32, vul77 31 / 41, mtq48 24 / 30, pyr78 24 / 30, asg100 62 / 85,
  dust24 33 / 40, tor22 28 / 33, nap20t 25 / 39, nap20b 23 / 28.
- Default options: asg100d 67 -> 66 / 142 -> 141; unchanged: asr255d 324 / 361, asf256d 91 / 101, dust24d 55 / 70,
  rip90d 33 / 60, sans95d 34 / 42.
Checks against 6.43's engine (run_644.sh, a1420d0 against 896d262):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: 592/592 identical, pictures and states (round 13 has no Reduced cut).
- 15 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94, 77 and 48; 1400-2600 frames): default
  identical; portable (the last ten) identical; with the 386 options and the state switches identical too, pictures and
  states.
- The public tree's DOS programs are the timed build (dos644_a1420d0): gfx.c and natives.c as clean's, main.c clean's
  hunks over the public -checkdata lines; SAVECONV.EXE unchanged; its Linux build against clean a1420d0: hc 592/592
  identical.
- No x87 in the no-FPU assembly (36 files); the image's 124 x87-looking bytes (6.43: 136) are data in .text (bvars.o 26,
  natives_init's tables 22, pm_pow's constants 22, ...) and DJGPP's exception module; the same 213 library members as
  6.43.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.43 against 6.44, -fhash 1 over the whole run):
  all 23 windows identical in both programs, every frame: in the default game asr255d, asf256d, sans95d, gly135d,
  mex81d, muf56d, mem85d, undx92d, rip90d, neo94d, bara49d, bara76d, mtq48d, pyr78d and vul77d; with the 386 options
  sans95, gly135, mem85, rip90, neo94, muf56, mex81 and undx92.
- 8 MB (DOSBox memsize=8): at game start without options 1932 KB free with UTNOFPU and 2252 KB with UNDERTAL, after 3
  frames 1804 / 2188, as in 6.43; with the 386 options 1868 KB in every window (6.43: 1932): round 13's growth (UTNOFPU
  +12.8 KB and its tables) crossed one 64 KB step on top of what -lite allocates at start; the default game's windows
  (asf256d, asr255d, rip90d, sans95d) still start at 1932. With UTNOFPU undx92, neo94, mex81, muf56, asr255, asf256,
  bara49, bara76, mtq48, pyr78, vul77, sans95 and rip90 with the 386 options and asr255d, asf256d, sans95d and rip90d in
  the default game run to the end within 0.5 ms of the 16 MB times (asr255d +0.44), no errors. With -debug the memory
  guard works harder: asf256 11 times, 538 KB (6.43: 8, 508); asf256d 10 times, 431 KB (10, 408); asr255d twice, 285 KB
  (180); pyr78 once, 93 KB (8); vul77 once, 75 KB (none); asf256d ends with 0 KB free (12).
- sans95d +1.0 ms with a 387 in the timing runs, all of it step time: with -ftlog both builds give the same (33.42 /
  33.39 ms), the build layout. nap20t +0.4 / +0.3 is real and small: Napstablook's tears make a new transform every
  frame, so the second transform table's lookup and copy are paid without a hit (with -ftlog 24.13 -> 24.51 ms).

## 6.43 in short
B's round 12 (clean 7c81228..896d262) on 7c81228 (6.42). For round 13, B works on Glyde's shots (spec 103: two turned
see-through blits a shot, ~140 a frame), the set-up of small turned blits (Glyde, Asriel's stars, Mettaton EX) and a
rule for kept pictures too big to keep.
- Exact (the default game and the 386 options): d38c998, kept turned pictures. A turned blit asked for again with the
  same numbers is drawn from the pixels the walk drew before: recorded with the identity map on a cleared canvas, kept
  as runs, each pixel stored through the mode's own store (map, blend or fixed colour). Moved by whole pixels where x, y
  and the view's offset are multiples of 2^-20 below 2^20 and the view's scales powers of two from 1/4 to 4 (every dx,
  dy exact), only if it was recorded whole and is at most 638 columns wide. 8 pictures, 48 KB, given back by the memory
  guard; not for images below 1024 px; test switches -norotkeep, -norotshift. 5a35f32: the fractional geometry without
  margins where x or y is a multiple of 2^-12 (the double code's samples and box are exact there). 3151ec9, spec 034:
  Memoryhead's rows in whole numbers and exponent moves where the doubles give the same values. 896d262: the turned
  walk's row tables kept while the image stays; an unblended turned sprite stored without the identity map's reads.
- A read the code: the walk stores only through one pointer a row (the canvas while recording, else the target); rowo
  and rw_rowp are written in one place each and keyed by the image's width and address; the walk's returns before the
  clip flag are the same for any whole-pixel move (an empty picture moved stays empty); rk_draw's stores are the walk's
  for every mode; the Memoryhead rows' values are the doubles' (powers of two only, normal values well inside the range,
  zeros kept).
- Memory: in clean's own build UNDERTAL.EXE crossed one 64 KB step with the kept pictures (8 MB game start 2316 -> 2252
  KB); A kept them (sans95 about 5 ms with a 387). The public programs, which carry -checkdata, did not move: at 8 MB
  1932 KB (UTNOFPU) and 2252 KB (UNDERTAL) free at game start, as in 6.42.
- Not done: rip90's fire (new angles every frame), asf256's make_color_hsv and turned stars (below 1024 px, a new angle
  each frame), asg100's helix step; the recorder's rest rule unchanged (rests kept long).
Harness, ms a frame (387 / no FPU), 6.42 -> 6.43:
- 386 options: sans95 62 -> 57 / 101 -> 88, mem85 35 -> 35 / 76 -> 69, undx92 45 -> 44 / 58 -> 55, mex81 49 -> 49 / 78
  -> 76; unchanged within ~1 ms: asr255 73 / 93, asf256 97 / 130, gly135 181 / 220, rip90 36 / 64, neo94 46 / 52, muf56
  43 / 57, bara49 25 / 32, bara76 25 / 32, vul77 31 / 41, mtq48 24 / 30, pyr78 24 / 30, asg100 62 / 86, dust24 33 / 40,
  tor22 28 / 33, nap20t 24 / 39, nap20b 23 / 28.
- Default options: sans95d 33 -> 33 / 43 -> 42; unchanged: asr255d 324 / 361, asf256d 91 / 102, asg100d 67 / 142,
  dust24d 55 / 70, rip90d 33 / 60.
Checks against 6.42's engine (run_643.sh, 896d262 against 7c81228):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: 592/592 identical, pictures and states (round 12 has no Reduced cut).
- 15 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94, 77 and 48; 1400-2600 frames): default
  identical; portable (the last ten) identical; with the 386 options and the state switches identical too, pictures and
  states.
- The public tree's DOS programs are the timed build (dos643_896d262): gfx.c and natives.c as clean's, main.c clean's
  two hunks over the public -checkdata lines; SAVECONV.EXE unchanged; its Linux build against clean 896d262: hc 592/592
  identical.
- No x87 in the no-FPU assembly (36 files); the image's 136 x87-looking bytes (6.42: 258) are data in .text (bvars.o 26,
  natives_init's tables 24, pm_pow's constants 22, ...) and DJGPP's exception handler; the same 213 library members as
  6.42.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.42 against 6.43, -fhash 1 over the whole run):
  all 23 windows identical in both programs, every frame: in the default game asr255d, asf256d, sans95d, gly135d,
  mex81d, muf56d, mem85d, undx92d, rip90d, neo94d, bara49d, bara76d, mtq48d, pyr78d and vul77d; with the 386 options
  sans95, gly135, mem85, rip90, neo94, muf56, mex81 and undx92.
- 8 MB (DOSBox memsize=8): at game start 1932 KB free with UTNOFPU and 2252 KB with UNDERTAL, after 3 frames 1804 /
  2188, all as in 6.42 (clean's own UNDERTAL build crossed a 64 KB step; the public one, with -checkdata, was past it
  already). With UTNOFPU undx92, neo94, mex81, muf56, asr255, asf256, bara49, bara76, mtq48, pyr78, vul77, sans95 and
  rip90 with the 386 options and asr255d, asf256d, sans95d and rip90d in the default game run to the end within 0.6 ms
  of the 16 MB times (asr255 +0.55, the rest within 0.3). With -debug (2-4 ms more step): the memory guard gave back as
  much as in 6.42 (asf256 8 times, 508 KB; asf256d 10 times, 408 KB, 6.42 442; asr255 3 times, 167 KB; asr255d twice,
  180 KB; pyr78 once, 8 KB); free at the end sans95 412 KB (6.42: 476, the kept pictures), asf256 12 (12), asr255 220
  (220), rip90 384 (384).
- bara49 -0.8, pyr78 -1.1 and nap20t -1.0 ms with a 387 and bara76 -0.7 without in the timing runs, all of it step time:
  with -ftlog both builds give the same within 0.2 ms (bara49 25.25 / 25.31, pyr78 23.87 / 23.80, nap20t 24.32 / 24.13,
  bara76 31.97 / 32.08 ms): 6.42's layout steps there (+0.9, +1.0, +0.9, +0.8) gone again.

## 6.42 in short
B's round 11 (clean 440d89f..7c81228) on 72f4c17 (6.41). For round 12, B profiles the ten slowest windows again and
works on turned blits (sans95's skulls: 27 / 44 ms), the soft-float hot spots without a 387 (mem85, rip90, mex81,
sans95) and a cost-based rest rule for the frame recorder.
- Exact (the default game and the 386 options): 440d89f, spec 100's obj_gasterblaster Draw in C (the skull, the
  approach and turn, the mouth, and while firing the speed, the beam's size and fade - destroyed at bt <= 2 and still
  drawn that frame -, the edge stops with the fourth test x against -sprite_height as written, the four random numbers,
  the three lines and the eight collision_line tests, each hit the parent's event_user(7)); the first firing frame
  (btimer 0) is the VM's. gfx.c's 32 blend tables (64 KB) are made at the first blend; without the memory, one table
  is made again for each alpha (the same pixels: A forced that path and ran hc against the normal build). 7c81228, spec
  101 in part: obj_mneo_body and obj_mettattackgen (not drawn at alpha 0) in C.
- Exact pictures, a speed rule: 24d8a82, the frame recorder (dr.c) rests in a battle with more than 32 ops when three
  recorded frames in a row draw more than 1.5 times their ops (rip90: ~120 fire bullets, ~28 changed rectangles a
  frame). With the 386 options the frames drawn whole get -lite's at-once cuts, so those show on more frames: the
  falchions and Pyrope's feet (whole-degree pictures), spec 089's shading rows (Mettaton EX, Undyne the Undying, battle
  89's body), the final form's wings' walls (solid, every other frame). A looked at the changed frames: only that
  decoration differs; the bullets, the soul and the box are the same.
- Not done: the rest of spec 101 and spec 102 (little gain for ~2-5 KB of no-FPU code each); OBJ_NOMSCWRITER (Muffet's
  writer has speed 2 and turns 20 degrees a frame: spec 101's shortcut does not apply; its whole-degree sines are
  cached already).
Harness, ms a frame (387 / no FPU), 6.41 -> 6.42:
- 386 options: rip90 50 -> 36 / 82 -> 64, sans95 66 -> 62 / 106 -> 101, undx92 46 -> 45 / 59 -> 58, neo94 46 -> 46 / 53
  -> 52; unchanged within ~1 ms: asr255 73 / 93, asf256 96 / 129, gly135 181 / 220, mem85 35 / 76, mex81 49 / 78, muf56
  43 / 57, bara49 26 / 32, bara76 25 / 33, vul77 31 / 41, mtq48 24 / 30, pyr78 25 / 30, asg100 63 / 86, dust24 33 / 40,
  tor22 28 / 33, nap20t 25 / 39, nap20b 23 / 28.
- Default options: rip90d 49 -> 33 / 80 -> 60; unchanged: asr255d 324 / 362, asf256d 91 / 102, asg100d 67 / 142, dust24d
  55 / 70, sans95d 33 / 43.
Checks against 6.41's engine (run_642.sh, 7c81228 against 72f4c17):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: the states identical in all 592; the pictures differ only in battle49
  (from frame 1037), battle76 (996), battle78 (1070) and battle89 (1270): the frames the recorder now draws whole.
- The one-table blend path (gfx.c's calloc made to fail in a test build) against the normal build: hc 592/592 identical
  in the default game and 592/592 with the 386 options.
- 15 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94, 77 and 48; 1400-2600 frames): default
  identical; portable (the last ten) identical; with the 386 options the states identical in all 15, and the pictures
  differ only in 256 (from frame 1041), 81 (from 2112) and 92 (from 2047): the frames the recorder draws whole.
- The public tree's DOS programs are the timed build (dos642_7c81228); SAVECONV.EXE unchanged; its Linux build against
  clean 7c81228: hc 592/592 identical.
- No x87 in the no-FPU assembly (36 files); the image's 258 x87-looking bytes are data in .text (132 of them after
  natives_init: natives.c's name table and constants); the same 213 library members as 6.41.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.41 against 6.42, -fhash 1 over the whole run):
  in the default game asr255d, asf256d, sans95d, gly135d, mex81d, muf56d, mem85d, undx92d, rip90d, neo94d, bara49d,
  bara76d, mtq48d, pyr78d and vul77d identical in both programs, every frame; with the 386 options sans95, gly135,
  mem85, rip90, neo94, muf56 and mex81 identical too; undx92 differs in frames 2047-2051 only, the same in both programs
  (x92's frames drawn whole: the body in rows).
- 8 MB (DOSBox memsize=8): at game start 1932 KB free with UTNOFPU (6.41: 1868) and 2252 KB with UNDERTAL (6.41: 2252);
  after 3 frames 1804 / 2188 (6.41: 1804 / 2124). With UTNOFPU undx92, neo94, mex81, muf56, asr255, asf256, bara49,
  bara76, mtq48, pyr78, vul77, sans95 and rip90 with the 386 options and asr255d, asf256d, sans95d and rip90d in the
  default game run to the end within 0.4 ms of the 16 MB times (bara76 1.0 ms faster). With -debug (2-4 ms more step):
  the memory guard gave back as much as in 6.41 (asf256 8 times, 508 KB, 6.41 528; asr255 3 times, 167 KB in both;
  sans95 and rip90 none); free at the end asf256 12 KB (6.41: 8), asr255 220 (220), sans95 476 (412), rip90 384 (384).
- bara49 +0.9, pyr78 +1.0 and nap20t +0.9 ms with a 387 and bara76 +0.8 without in the timing runs (a second run gives
  the same): with -ftlog both builds give the same (bara49 25.32 / 25.25, pyr78 23.84 / 23.87, nap20t 24.36 / 24.32,
  bara76 31.96 / 31.97 ms): the build-layout effect; mex81 and tor22 -1.1 without a 387 are 6.41's layout steps (+1.0,
  +0.9) gone again.
- Frame dumps (scratch only) of the 386 options' changed frames, 6.41 against 6.42: battle49 and battle76 the falchions
  and battle78 Pyrope's feet (kept whole-degree pictures), battle89 and x92 the fading bodies in rows instead of
  dithered, m81 a few shading pixels on the body, f256 the wings' pattern solid instead of dithered (1041-1070,
  1073-1074, then from 1103 on: the recorder's rests); the bullets, the soul, the box and the text the same.

## 6.41 in short
B's round 10 (clean 35a90f6..72f4c17) on 3c3fdea (6.40). For round 11, A's specs 100-102 (c28ce04, B's question 092:
Sans's Gaster Blasters, the smaller Draws of seven battles, OBJ_NOMSCWRITER, rip90's default-drawn fire, the green
soul's shield).
- Exact (the default game and the 386 options): 35a90f6, specs 097 and 099 in C (obj_vulkincloud - destroyed below
  0.05 alpha and still drawn that frame -, obj_vulkinbody, obj_tsunderplane_body with fall or hurt frames left to the
  VM, obj_asgoreb_body with party[] written exactly for the spear, obj_purplegradienter's ten bands through
  ossafe_fill_rectangle); "phase" has two slots too (key_in picks the slot the instance holds); f6c3984, spec 098's
  obj_answernodule in C (drawn still with "Shaky text: still", its random numbers still made); obj_questionasker stays
  in the VM (its Draw is the quiz's state machine).
- Lossy, -lite only: 72f4c17, Vulkin's clouds unturned and his face at scale 2, the purple glow in five bands, the
  guards' falchions and Pyrope's feet from kept pictures at whole degrees (their own table: 64 pictures, at most 96 KB,
  given to the memory guard first, made at first use). Tsunderplane's blush and the question text cache not done.
Harness, ms a frame (387 / no FPU), 6.40 -> 6.41:
- 386 options: bara49 32 -> 25 / 39 -> 32, bara76 31 -> 25 / 39 -> 32, vul77 38 -> 31 / 49 -> 41, mtq48 27 -> 24 / 38 ->
  30, pyr78 27 -> 24 / 35 -> 30, asg100 65 -> 63 / 89 -> 86; unchanged within ~1 ms: asr255 73 / 93, asf256 97 / 129,
  gly135 181 / 220, sans95 66 / 106, mem85 35 / 76, mex81 49 / 79, neo94 46 / 53, undx92 46 / 59, rip90 50 / 82, muf56
  43 / 57, dust24 33 / 40, tor22 28 / 34, nap20t 24 / 39, nap20b 23 / 28.
- Default options: asg100d 69 -> 67 / 144 -> 142; unchanged: asr255d 324 / 362, asf256d 91 / 102, dust24d 55 / 70,
  sans95d 33 / 43.
Checks against 6.40's engine (run_641.sh, 72f4c17 against 3c3fdea):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: the states identical in all 592; the pictures differ only in battle49,
  battle51, battle52, battle76, battle77, battle78, battle79, battle101 and walk_bringitinguys (round 10's cuts).
- 15 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94, and now 77 and 48; 1400-2600 frames):
  default identical; portable (the last ten) identical; with the 386 options the states identical in all 15, and the
  pictures differ only in 100 (from frame 1778) and 101 (from 961): the purple glow, 48 (from 1232): the still answers,
  and 77 (from 961): the clouds and the face.
- The public tree's DOS programs are the timed build (dos641_72f4c17); SAVECONV.EXE unchanged; its Linux build against
  clean 72f4c17: hc 592/592 identical.
- No x87 in the no-FPU assembly (36 files); the image's 118 x87-looking bytes are data in .text.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.40 against 6.41, -fhash 1 over the whole run):
  in the default game asr255d, asf256d, sans95d, gly135d, mex81d, muf56d, mem85d, undx92d, rip90d, neo94d, bara49d,
  bara76d, mtq48d, pyr78d and the new vul77d identical in both programs, every frame; with the 386 options sans95,
  gly135, mem85, rip90, neo94, muf56, mex81 and undx92 identical too (46 of 46).
- 8 MB (DOSBox memsize=8): at game start 1868 KB free with UTNOFPU (6.40: 1932) and 2252 KB with UNDERTAL (6.40: 2252);
  after 3 frames 1804 / 2124 (6.40: 1804 / 2188): the new handlers' code crossed one 64 KB step in the public build
  (B's clean build stays at 1932). With UTNOFPU undx92, neo94, mex81, muf56, asr255, asf256, bara49, bara76, mtq48,
  pyr78 and vul77 with the 386 options and asr255d and asf256d in the default game run to the end, within 0.7 ms of
  the 16 MB times.
- mex81 +1.0 and tor22 +0.9 ms without a 387 in the timing runs; with -ftlog both builds give the same (mex81 77.73 /
  77.71, tor22 33.05 / 33.01 ms): the build-layout effect.
- Frame dumps (scratch only): groups 77, 100 and 76 with the 386 options at frame 1780, 6.40 against 6.41: Vulkin's
  puffs unturned, Asgore's purple glow in five bands, the guards' falchions as before; the text and bullets the same.

## 6.40 in short
B's round 9 (clean 8c3bb0e..3c3fdea) on 847473b (6.39). For round 10, A's specs 097-099 (3a33383, B's question 091:
Vulkin and Tsunderplane, Mettaton's quiz's answers and asker, Asgore's body and the purple glow).
- Exact (the default game and the 386 options): 8c3bb0e, specs 090-093 in C: obj_roundedge's Draw (the 80 strips'
  arguments in C, strips that draw nothing not made; the frame ftimer 670 -> 671 left to the VM), the afterimages', the
  trails' and the stars' events (make_color_hsv cached by its arguments' bits), obj_afinal_body's Draw (frames with
  ucon 1/4/6, bcon 1/6 or darker 1 left to the VM; an alpha-0 black fill skipped), the writer's \z code (Asriel's
  check text in the C writer; a shaken sign stops the text being kept); the variable "hp" has two slots (inst_key_of
  picks the instance's); f32dec8, specs 094-096 in C (obj_barabody, obj_mettatonb_body, obj_pyropebody).
- Lossy, -lite only: 3c3fdea, in those three bodies any part turned by 5 degrees or less drawn upright (Mettaton's box
  no longer rocks, the guards' fists and Pyrope's heads no longer tilt; the falchions, Pyrope's swinging feet and
  Mettaton sliding still turn), the guards' legs and shoes at scale 2. Asriel's check text drawn still under the still
  options (it was left to the VM, which shook it).
- The handlers' code: ~49 KB of text in UTNOFPU, 44 KB in UNDERTAL: 64 KB less free at 8 MB (as 6.38).
Harness, ms a frame (387 / no FPU), 6.39 -> 6.40:
- 386 options: mtq48 43 -> 27 / 55 -> 38, pyr78 41 -> 27 / 50 -> 35, bara49 37 -> 32 / 46 -> 39, bara76 37 -> 31 / 47 ->
  39, asr255 102 -> 73 / 147 -> 93, asf256 111 -> 97 / 152 -> 130; unchanged within ~1 ms: vul77 38 / 49, gly135 180 /
  220, sans95 66 / 106, mem85 35 / 76, mex81 49 / 78, neo94 46 / 53, undx92 46 / 59, rip90 50 / 82, muf56 43 / 57,
  asg100 65 / 89, dust24 33 / 40, tor22 28 / 33, nap20t 24 / 39, nap20b 23 / 28.
- Default options: asr255d 345 -> 324 / 408 -> 362, asf256d 93 -> 91 / 105 -> 102; unchanged: asg100d 69 / 144, dust24d
  55 / 70, sans95d 33 / 43.
Checks against 6.39's engine (run_640.sh, 3c3fdea against 847473b):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: the states identical in all 592; the pictures differ only in battle48,
  battle49, battle52, battle76, battle78, walk_bringitinguys and walk_quizholder (the bodies' small turns upright).
- 13 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94; 1400-2600 frames): default identical;
  portable (the last eight) identical; with the 386 options states and pictures identical in all 13.
- The public tree's DOS programs are the timed build (dos640_3c3fdea); SAVECONV.EXE unchanged; its Linux build against
  clean 3c3fdea: hc 592/592 identical.
- No x87 in the no-FPU assembly (36 files); the image's 150 x87-looking bytes are data in .text.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.39 against 6.40, -fhash 1 over the whole run):
  in the default game asr255d, asf256d, sans95d, gly135d, mex81d, muf56d, mem85d, undx92d, rip90d, neo94d and the new
  bara49d, bara76d, mtq48d and pyr78d (the bodies of specs 094-096) identical in both programs, every frame (1020 to
  2070 frames each); with the 386 options sans95, gly135, mem85, rip90, neo94, muf56, mex81 and undx92 identical too
  (44 of 44).
- 8 MB (DOSBox memsize=8): at game start 1932 KB free with UTNOFPU (6.39: 1996) and 2252 KB with UNDERTAL (6.39:
  2316), as in 6.38: the new handlers' code (about 49 KB in UTNOFPU, 44 KB in UNDERTAL) crossed a 64 KB step. With
  UTNOFPU undx92, neo94, mex81, muf56, asr255, asf256, bara49, mtq48 and pyr78 with the 386 options and asr255d and
  asf256d in the default game run to the end, within 0.6 ms of the 16 MB times (mtq48 1.0 ms).
- tor22 -1.1 ms in the step with a 387 (29.0 -> 27.9): 6.39's +1.0 gone again, the build-layout effect.
- Frame dumps (scratch only): groups 48, 76 and 78 with the 386 options, frames 1500 and 1515, 6.39 against 6.40: the
  bodies in place, the small tilts gone; the text, boxes and bullets as before.

## 6.39 in short
B's round 8 (clean 33b57b1..847473b) on e6fae3f (6.38). For round 9, A's specs 090-093 (d8c41df, B's question 090:
Asriel's fights and the writer's \z code) and 094-096 (e90659d: the bodies of the Royal Guards, Mettaton's box form
and Pyrope, first in those battles' profiles).
- Exact (the default game and the 386 options): 33b57b1, spec 088 (obj_mettb_body's Draw, Mettaton EX's body) in C
  (fadewhite left to the VM); 4fed992, Mettaton EX's ratings keep the box title (keyed on the ratings' bits, the
  language, the text table, the name and the gold), the lines' strings and the wide lines' corners while their inputs
  are the same; 7d069ff + 402194c, round 7's tables made at first use (gused, rowo, rowo32, the walls' large block,
  wl_cu, the sin/cos table, cfm, lw_cache; on a failed allocation the old path), the walls' column tables and holes
  static again at 640 columns (pointers to them in the innermost loops cost the default game 2-8 ms); 847473b, the star
  trails' lines: the clip box once a line and a pointer-stepped path for a line wholly inside (the same pixels).
- Lossy, -lite only: 24609af, Asriel's walls redrawn every other drawn frame in both fights (the frame between shows the
  walls of the frame before; a frame where obj_roundedge draws its flash is drawn in full); 847473b, his afterimages
  drawn for even instance ids only (lite table value 253; the others' Draw events run without drawing).
Harness, ms a frame (387 / no FPU), 6.38 -> 6.39:
- 386 options: asr255 145 -> 102 / 203 -> 147, asf256 125 -> 111 / 165 -> 152, mex81 51 -> 49 / 81 -> 79; unchanged
  within ~1 ms: gly135 180 / 219, sans95 66 / 106, mem85 35 / 76, neo94 46 / 53, undx92 46 / 59, rip90 50 / 82, muf56 42
  / 56, asg100 65 / 89, dust24 33 / 40, tor22 29 / 33, nap20t 24 / 39, nap20b 23 / 28.
- Default options: asf256d 96 -> 93 / 107 -> 105; unchanged: asr255d 345 / 408, asg100d 69 / 144, dust24d 55 / 70,
  sans95d 33 / 43.
Checks against 6.38's engine (run_639.sh, 847473b against e6fae3f):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: the states identical in all 592; the pictures differ only in
  walk_afinaltest (the walls every other frame).
- 13 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94; 1400-2600 frames): default identical;
  portable (the last eight) identical; with the 386 options the states identical in all 13, and the pictures differ
  only in 255 (from frame 1631: the walls and the afterimages) and 256 (from 967: the walls).
- The public tree's DOS programs are the timed build (dos639_847473b; they differ from B's clean-tree build by the
  public tree's own files: SETUP's data check, main.c); SAVECONV.EXE unchanged; its Linux build against clean
  847473b: hc 592/592 identical.
- No x87 in the no-FPU assembly (36 files); the image's 141 x87-looking bytes are data in .text.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.38 against 6.39, -fhash 1 over the whole run):
  in the default game asr255d, asf256d, sans95d, gly135d, mex81d, muf56d, mem85d, undx92d, rip90d and neo94d identical
  in both programs, every frame (1020 to 2070 frames each); with the 386 options sans95, gly135, mem85, rip90, neo94,
  muf56, mex81 and undx92 identical too (36 of 36).
- 8 MB (DOSBox memsize=8): at game start 1996 KB free with UTNOFPU (6.38: 1932) and 2316 KB with UNDERTAL (6.38:
  2252): round 7's tables are made at first use. With UTNOFPU undx92, neo94, mex81, muf56, asr255 and asf256 with the
  386 options and asr255d and asf256d in the default game run to the end, within 0.7 ms of the 16 MB times (asf256
  1.8 ms slower).
- tor22 +1.0 and nap20t -0.9 ms in the step with a 387 in the timing runs; with -ftlog both builds give the same
  (tor22 10.50 / 10.45, nap20t 5.62 / 5.77 ms): the build-layout effect.
- Frame dumps (scratch only): asr255 frames 1700-1703 and asf256 1760-1763 with the 386 options: the walls in place
  (every other frame the previous frame's), the afterimage trail sparser, the stars, trails and text as before.

## 6.38 in short
B's round 7 (clean 7419d9a..6abb057) and its follow-up e6fae3f, on 6621042 (6.37). A's specs 085-089 (9e72c0e).
- Exact (the default game and the 386 options): 7419d9a, Asriel's walls in the default game under dithered alpha put
  together from f820fdb's composition (each pixel once, by the topmost strip with a texel there; with blended alpha
  and under -lite unchanged); 94f9d5f, spec 084 (obj_cfire's Step) in C; 7b051a0 + c1c1c71, tint tables made entry by
  entry for the indices an image uses (turnkeep reads only those); 79a2a67 + c1c1c71, a turned blit at alpha through
  the alpha's map where its rows pay and with jumps over transparent runs for sparse images; d260967, dithered blits
  visit only the screen door's dots; 7bb34cb, 45a10b0, 6abb057: specs 087, 086, 085 in C (obj_undynex_body's slash,
  movetype 2, stays in the VM; the ratings' user events and scr_gettext run in the VM).
- Lossy, -lite only: 1366da0, the walls a step coarser (each even row's texels on the odd row below, spec 082's
  variant); 9eea10a + e6fae3f, spec 089: the two full-screen shadings (obj_mettattackgen's rectangle, the darkener
  obj_npc_marker with sprite 1084) in rows (ls_rowpat below the screen door's threshold) above the target row showing
  room y 395, the exact screen door from there down (the HP line and the buttons: in rows their digits broke up, A's
  frame check); the generator's rows in any battle without obj_upbox_pl / obj_upbox_new_pl, the darkener's while
  obj_undyne_ex, obj_undyneboss or obj_ripoff_undyne exists (A logged what is drawn under them in groups 40-100: 47,
  80, 81, 87, 89, 92 have shadings, nothing that can hurt under them; 95 is Sans's 8-frame marker, left alone);
  Mettaton NEO's wings unturned; obj_undynex_body's turned parts from kept pictures (Muffet's and Mettaton EX's were
  slower that way).
Harness, ms a frame (387 / no FPU), 6.37 -> 6.38:
- 386 options: asr255 184 -> 145 / 232 -> 203, asf256 173 -> 125 / 214 -> 165, mex81 62 -> 51 / 92 -> 81, neo94 79 -> 46
  / 86 -> 53, undx92 54 -> 46 / 68 -> 60, rip90 59 -> 51 / 93 -> 82, muf56 44 -> 42 / 59 -> 57; unchanged within ~1 ms:
  gly135 180 / 219, sans95 65 / 105, mem85 34 / 75, asg100 65 / 89, dust24 33 / 40, tor22 28 / 33, nap20t 25 / 39,
  nap20b 23 / 28.
- Default options: asr255d 984 -> 345 / 1064 -> 408, asf256d 171 -> 96 / 187 -> 107; unchanged: asg100d 69 / 144,
  dust24d 55 / 70, sans95d 34 / 43.
Checks against 6.37's engine (run_638.sh, e6fae3f against 6621042):
- hc: default and portable 592/592 identical; the natives against -nonative 592/592.
- With the 386 options and the state switches: the states identical in all 592; the pictures differ only in battle89
  and battle92 (the shadings), battle94 (NEO's wings) and walk_afinaltest (the coarser walls).
- 13 long battles (22, 20, 24, 100, 101, 255, 256, 95, 81, 56, 92, 90, 94; 1400-2600 frames): default identical;
  portable (the last eight) identical; with the 386 options the states identical in all 13, and the pictures differ
  only in 255 (from frame 1631) and 256 (from 966): the walls, 81 (from 1154) and 92 (from 972): the shadings, and 94
  (from 961): the wings.
- The public tree's DOS programs are byte for byte the timed build (dos638_e6fae3f); SAVECONV.EXE unchanged; its
  Linux build against clean e6fae3f: hc 592/592 identical.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.37 against 6.38, -fhash 1 over the whole run):
  in the default game asr255d, asf256d, sans95d, gly135d, mex81d, muf56d, mem85d, undx92d, rip90d and neo94d identical
  in both programs, every frame (1020 to 2070 frames each); with the 386 options sans95, gly135, mem85, rip90 and muf56
  identical, and mex81 (from frame 1152: the shading), undx92 (from 972: the darkener and the body) and neo94 (from 961:
  the wings) differ, as meant.
- 8 MB (DOSBox memsize=8, UTNOFPU): round 7's new static tables (~105 KB of bss, mostly the walls' buffers) leave 1932
  KB free at game start (6.37: 2060 KB); undx92, neo94, mex81 and muf56 with the 386 options and asr255d and asf256d in
  the default game run to the end in the same time as with 16 MB (within 0.7 ms). B allocates those tables at first use
  in round 8.
- No x87 in the no-FPU assembly (36 files); the image's 191 x87-looking bytes are data in .text.
- Frame dumps (scratch only): groups 81, 92, 47, 80, 87 and 89 with the 386 options: the HP line and the buttons
  identical to 6.37 (the screen door), the shadings in rows above them, the bullets the same.
- nap20t and rip90: the step +0.9 ms with a 387 in the timing runs (6abb057 -> e6fae3f changed only gfx.c's
  shadings); with -ftlog both builds give the same times (5.62 and 10.08 ms): the build-layout effect again.

## 6.37 in short
B's round 6 (clean 1fa9dd5) without f820fdb, which A reverted (clean 6621042). Spec 084 (A, obj_cfire's Step) is in
clean 3268628 for round 7.
- Lossy, -lite only (spec 083, f30dd18): obj_ultimatrail's four lines with integer arithmetic (whole-pixel ends, the
  same colour, width 1-4 so the tail still tapers; opaque lines only); obj_afterimage_asriel drawn only at alpha 0.25
  or more, and one in two of those (counted at each one's first Draw).
- Exact, UT_FIXED_PATHS builds (the no-FPU program and Linux): d8ebbbe, a turned sprite's or turned collision box's
  sine and cosine at a whole number of degrees from a 360-entry table (all whole angles -4100..4100 identical);
  1fa9dd5, a blit's set-up in fixed point where the part's height is not a whole number (Memoryhead's ~147 one-row
  slices a frame), with a margin on every rounding decision.
- Dropped: f820fdb drew spec 082's walls at the call's own alpha, front to back. Under dithered alpha that is the
  original picture exactly (B: the same pictures as 42f95d4), but under -lite it was 50 % slower than 6.36's opaque
  walls: asr255 287.3 / 344.8 ms against 183.8 / 232.2, asf256 200.7 / 242.5 against 173.0 / 213.7. Under Scenery:
  Reduced the faster look wins (the user's rule). It can come back as the default game's path under dithered alpha,
  where the original's 13 layers cost ~1 s a frame (B's round 7, item 1).
Harness, ms a frame (387 / no FPU), 6.36 -> 6.37:
- 386 options: asr255 278 -> 184 / 336 -> 232, asf256 183 -> 173 / 258 -> 214, gly135 179 / 232 -> 218, mem85 34 / 95
  -> 75; unchanged within ~1 ms: sans95 65 / 105, mex81 62 / 92, neo94 79 / 86, rip90 59 / 93, muf56 44 / 59, undx92
  54 / 68, asg100 65 / 89, dust24 34 / 41, tor22 28 / 33, nap20t 24 / 38, nap20b 23 / 29.
- Default options: asr255d 984 / 1071 -> 1064, asf256d 171 / 187, asg100d 69 / 144, dust24d 56 / 70; sans95d 33 ->
  35 / 42 -> 43: the step 5.3 -> 7.1 ms in both programs without -prof, but 5.2-5.3 in both builds with -prof or
  -ftlog (the per-frame logs agree): a build-layout effect, as B saw before.
Checks against 6.36's engine (run_637.sh):
- hc: default, portable and -nonative 592/592 identical.
- With the 386 options and the state switches: the states and the pictures identical in all 592.
- Eight long battles (22, 20, 24, 100, 101, 255, 256, 95): default identical; portable 255, 256 and 95 identical; with
  the 386 options the states identical in all 8, and the pictures differ only in 255 (from frame 1632: the
  afterimages) and 256 (from 1146: the trails).
- The public tree's DOS programs are byte for byte the timed build (dos637_op); its Linux build against clean
  6621042: hc 592/592 identical.
- DOS frame hashes (test builds printing FH to stdout, both programs, 6.36 against 6.37, -fhash 1 over the whole run):
  sans95, gly135, mem85, rip90 and neo94 with the 386 options, asr255d, asf256d, sans95d, gly135d, mex81d,
  muf56d and mem85d in the default game: identical in both programs, every frame (1020 to 2040 frames each).
- No x87 in the no-FPU assembly (36 files); the image's 126 x87-looking bytes are data in .text (bvar_set, pm_pow,
  natives and others).
- Frame dumps (scratch only): group 255 frame 1700 differs from 6.36 in 796 pixels (fewer afterimages), group 256
  frame 1760 in 2526 (the trails' whole-pixel ends); the walls are the same.

## 6.36 in short
B's round 5 (clean 2e10c3b, from A's spec 082). Lossy, -lite only: Asriel's walls (obj_roundedge's 78 stretched
spr_asrielbg strips, obj_afinal_body's six) drawn once a pixel, opaque and tinted, through the hook asriel_wall, called
only for sprite 2470's blits from those two Draws (156322c, d767c93; 2e10c3b restores draw_sprite_general_q's inlining).
Exact:
- tinted blits' colour tables, 64 kept and found by a hash of the colour (3a33f64);
- a narrow stretched blit's row that shows the same source row as the row above, copied from it (59dae0b);
- at quarter and half turns, a pixel next to a whole number taken from the bits (nw_floor, fuzzed on 30 M cases;
  9bb829d, 5ab57b1);
- polygon edges in fixed point with a margin, the doubles only near pixel edges: the Gaster Blasters' beams
  (2d9d81e);
- quarter and half turns walked by lines, each pixel's two floors looked up (d95256b; all builds; -norotaxis turns it
  off);
- one-pixel lines (e3f499a; 54bb298: flat lines, and long sides between whole points through a per-steps table) and
  polygon rows and vertices from the bits (2d91e4a). These are only in UT_FIXED_PATHS builds (the no-FPU program and
  the Linux test build): the 387 program keeps the double code for fills, lines and vertices, because DOSBox counts an
  x87 instruction as one and the integer walk made asf256 10.6 ms slower there;
- blended turned sprites by their own walk (c07a75c; Glyde's shots, no faster).
Harness, ms a frame (387 / no FPU):
- 386 options: asr255 1052 -> 278 / 1138 -> 336, asf256 286 -> 183 / 540 -> 258, sans95 178 -> 65 / 1080 -> 105, mex81
  61 -> 62 / 114 -> 92, neo94 85 -> 79 / 92 -> 86, muf56 44 -> 44 / 76 -> 59, undx92 54 -> 54 / 80 -> 68; unchanged
  within ~1 ms: gly135 179 / 232, mem85 34 / 95, rip90 59 / 93, asg100 65 / 89, dust24 34 / 41, tor22 28 / 33, nap20t
  24 / 38, nap20b 23 / 30.
- Default options: asr255d 1041 -> 984 / 1127 -> 1071, asf256d 171 -> 171 / 195 -> 187, asg100d 69 / 144, dust24d 56 /
  70 (sans95d's frames 1450-1510 come before the blasters in the default game: 33 / 42 in both).
Checks against 6.35's engine (run_636.sh):
- hc: default, portable and -nonative 592/592 identical.
- With the 386 options and the state switches: the states identical in all 592, and the pictures too, except
  walk_afinaltest (from frame 515: the final form's walls).
- Eight long battles (22, 20, 24, 100, 101, 255, 256, 95): default identical; portable 255, 256 and 95 identical; with
  the 386 options the states identical, and the pictures differ only in 255 (from 1631) and 256 (from 966).
- DOS frame hashes (test builds of the public tree printing FH to stdout, both programs, 6.35 against 6.36, -fhash 1
  over the whole run): sans95 and gly135 with the 386 options, asr255d, asf256d, sans95d, gly135d, mex81d and muf56d in
  the default game: identical in both programs, every frame (1510 to 2040 frames each).
- The public tree's build against clean 2e10c3b: hc 592/592.
- No x87 in the no-FPU assembly.
What A saw in the frame dumps (scratch only):
- Under the 386 quality (dithered alpha, the 4x4 bayer screen door), the original walls show, on the alpha dots, the
  texel of the topmost strip that is not transparent there, and black off the dots.
- The opaque version paints the off-dot pixels too, and leaves the transparent texels black (spr_asrielbg has some),
  so it looks brighter and blockier.
- B's round 6 changes rule 1 and rule 2 (spec 082) to draw at the call's own alpha, front to back. Under dithered
  alpha that is the original picture exactly.
- Spec 083 (A) covers Asriel's star trails (obj_ultimatrail: integer lines under Reduced; the star's End Step reads
  trail.xprev[12]) and his afterimages (obj_afterimage_asriel: drawn only at alpha 0.25 or more, one in two). On
  2e10c3b the afterimages' Draw, 23 a frame, is asr255's largest draw cost.

## 6.35 in short
B's round after 6.34 (clean 42f95d4, from A's spec 081): obj_mercybutton_part's Step in C, and under Scenery: Reduced a
MERCY piece removed once it falls for ever 1000 px below every view (only while the object has exactly its Create and
Step, no parent, not persistent, nothing collides with it; -statenomercypart leaves the pieces out of the state dump).
Exact: the helix's far test against the heart from its doubles' bounds (no whole position per helix; 13053f0, 42f95d4);
quick_spr's half copy kept by parity and a 4-8 px copy as two masked 4-px steps (7e73bd1); rot_xf_int (UT_FIXED_PATHS,
the no-FPU program and the Linux test build): a turned sprite's fixed-point walk entries from an integer sine/cosine and
the scales' reciprocals, the doubles only for pixels near a whole number (ROT_CHECK: 22.5 M pixels, no difference; the
commit message's 2^-40.5 bound does not hold from 2^12 degrees on, where eb9d55e sends angles to the doubles); the
writer's waving letters (spec 072) with constant offsets under the still options and whole-number turns and pens
(294ad5a), shaking letters and half-size glyph corners from bits (de307e2); prim_rect's fixed-point boxes for any alpha
(02e4a39); dbl_add_int (a whole number added on the high word: the helixes' s += 1, the VM's small adds; 85faa76);
integer boxes for fractional-corner rectangles and whole-scale one-colour sprites (5a105be); a turned box's products from
the integer sine (eb9d55e). Lossy, -lite only: Asgore's embers made and drawn one in eight (f278023); obj_asgorespear's
turned blits at the angle rounded to 1/4 degree, centred on a whole pixel, kept as runs once the same blit was asked for
in the frame before (aeeec18: ~350 pixels of asg100's frame 2280 differ; nothing in the fight reads pixels - the game's
draw_getpixel is only in obj_vaporized_old / obj_vaporacquirer, its screen captures in other scenes).
Harness, ms a frame (387 / no FPU), 386 options: asg100 98 -> 65 / 144 -> 89, dust24 34 -> 34 / 44 -> 40, tor22 30 -> 28 / 36 -> 33, nap20t 24 -> 24 /
41 -> 38, nap20b 24 -> 23 / 32 -> 29; default options: asg100d 69 -> 69 / 146 -> 143, dust24d 57 -> 56 / 74 -> 70. Checked against 6.34's engine
(run_635.sh): hc default, portable and -nonative 592/592 identical; with the 386 options (-statenodust -statenoember
-statenomercypart on both sides; the reference is a05b538 with only -statenomercypart added) the states identical in all
592, the pictures too except battle 101 (from frame 964: the spear and the embers); the busy battles played long: default
identical, 386 options states identical (pictures differ in 100 from frame 1781 and 101 from 964); d24 with -litedust 0
identical; the public tree's build against clean 42f95d4: hc 592/592 identical. No x87 in the no-FPU assembly (the
image's x87-looking bytes are jump tables in .text).
A's DOS survey (2026-12-08, 6.34, 386 options, ACTLOOP, battle frames 960-2160, mean / worst 60 frames, 387 / no FPU):
Asriel 255 407 / 456, worst 1051 / 1142 (obj_roundedge's 78 stretched spr_asrielbg strips at alpha 0.5 once the walls
show at battle frame ~671); Asriel's final form 256 185 / 247, worst 286 / 543 (obj_afinal_body's six strips); Sans 95
33 / 105, worst 173 / 1071 (the Gaster Blasters: draw_line_width beams and turned skulls, soft float); Glyde 135 65 / 85;
Mettaton EX 81 42 / 86; NEO 94 76 / 84; Amalgamate 85 32 / 64; Lost Soul Toriel/Asgore 90 38 / 63; Muffet 56 39 / 62;
Undyne the Undying 92 46 / 62; the rest under 45 ms without a 387 (Toriel 25, Papyrus 19). Spec 082 (Asriel's walls:
under Scenery: Reduced each wall pixel once, opaque) and the rest went to B's round 5.

## 6.34 in short
B's round after 6.33 (clean a05b538, from A's spec 080): Asgore's embers made in C (obj_orangeparticlegen's Step, an
ember's Create; under Scenery: Reduced the undrawn embers not made, ids and the nine random draws used up;
-statenoember leaves them out of the state dump). Exact: the helix sine memo of 6.33 (8ea8ea3) never hit (sv = +4 and
-4 differ only in bit 31, which its index dropped) - now it does; the heart's far test in 32 bits; native one-entry
events called straight from vm_run_event; rot_walk24j (the turned walk jumps empty space by a distance field: the spear
~12000 -> ~5400 steps a frame); the merged clear + dithered band with rep stosl (fade flushes 9.1 -> 3.7 ms); narrow
half-size copies 4 pixels a step; gravity straight up/down without its products (dust, embers); dr.c a turned op's box
from its bounding circle (no sin/cos: Napstablook's tears); inst_set_direction mod 360 in integers and the waving
writer's whole-number pens; sin/cos of whole-degree directions in a 360-entry table; spec 073's flame sine kept by its
step count; the dust's outside test in one call and <= 4x4 particles filled at once; a moving instance's box doubles
made only when read; dr.c's rest rule also in battles where the last compared frame redrew 3/4 of its ops (drawing at
once was cheaper there). Lossy, -lite only: embers made and drawn one in four. Also by design under -lite: a full-screen
fade is a palette fade while dr records (gfx.c lite_fade -> dr_pfade_note) and the stepped one when drawn at once, so
where the rest rule now draws at once (walk_water_undynebridgeend frames 619-622, 784-787: the end of Undyne's spear
attack) the fade steps; dr and -nodr have differed there under -lite since 6.25 (frames 40-58 too), not a fault.
Harness, ms a frame (387 / no FPU), 386 options: asg100 127 -> 98 / 204 -> 144, dust24 38 -> 34 / 50 -> 44, tor22 32 -> 30
/ 41 -> 36, nap20t 28 -> 24 / 51 -> 41, nap20b 24 -> 24 / 38 -> 32; default options: asg100d 81 -> 69 / 161 -> 146, dust24d 59 -> 57 / 83 -> 74. Checked
against 6.33's engine (run_634.sh): hc default, portable and -nonative 592/592 identical; with the 386 options
(-statenodust -statenoember on both sides; the reference is 0c79cf6 with only -statenoember added) the states identical
in all 592, the pictures too except battle 101 (embers) and walk_water_undynebridgeend (the fade); the busy battles
played long: default identical, 386 options states identical (pictures differ in 100 and 101: embers); d24 with
-litedust 0 identical. No x87 in the no-FPU assembly (the image's 91 x87-looking bytes are jump tables in .text).

## 6.33 in short
B's round after 6.32 (clean 0c79cf6, from A's specs 077-079): a monster's dust in C (natives.c: the particle's Create,
the vaporizer's Draw, the events that are only action_kill_object(), found by their bytes); with Scenery: Reduced the
particles 6.32 did not draw are not made at all, their ids and both random draws used up (the picture is 6.32's;
-statenodust leaves the particles out of the state dump for the checks). gfx.c quick_spr: battle sprites at scale 1,
unturned, alpha 1, in the half-scale view, drawn with whole numbers (the dust's fills, Asgore's fireballs; also from
dr.c's replay). Asgore's helix sines memoized by their exact arguments, the embers' sine and cosine from one reduction;
turned sprites far off the target not set up (Asgore's shattered MERCY button, at y ~190000); the turned-sprite walk
in its own function (rot_walk24, ~20 instructions a pixel on a 386 instead of ~30). Lossy, -lite only: Asgore's
embers drawn one in two (lite_plain bit 32). Harness, ms a frame (387 / no FPU), 386 options: asg100 157 -> 127 /
304 -> 204, dust24 59 -> 38 / 84 -> 50, tor22 34 -> 32 / 48 -> 41; default options: asg100d 97 -> 81 / 208 -> 161,
dust24d 71 -> 59 / 98 -> 83; nap20t, nap20b unchanged. Checked against 6.32's engine (run_633.sh): hc default,
portable and -nonative 592/592 identical; with the 386 options (-statenodust on both sides) the states identical in
all 592, the pictures too except battle 101 (the embers); the busy battles played long: default identical, 386
options states identical (pictures differ in 100 and 101: embers); d24 with -litedust 0 identical. No x87 in the
no-FPU assembly.

## 6.32 in short
Scenery: Reduced draws a monster's dust thinner: one particle (obj_whtpxlgrav) in four (clean 227659b sets
g_lite_dust 2; B's 7165786 leaves the others out of the draw list: they exist and move, the game is the same;
-litedust N, 0 all). The cut had been rejected after 6.31 by A while the user slept; the user wants it (thinning
decoration is what Scenery: Reduced is for). dust24 with the 386 options: 72 -> 59 ms a frame (387), 97 -> 84 ms (no
FPU). Checked against 6.31 (run_632.sh): hc default and portable identical; with the 386 options the state identical
in all 592 and, with -litedust 0, the pictures too (with the cut 71 battles' pictures differ: the dust); the busy
battles played long with the 386 options, state identical every frame.

## 6.31 in short
B's 558bc2f (gfx.c): the blit set-up of unrotated sprites at fractional positions in fixed point (32 fraction bits;
the doubles only within 2^-20 of a rounding edge, or 16 units of 2^-32 for the 16.16 sampling start), where the
integer set-ups apply (whole rectangle and origin, power-of-two scales, fixed view offset) and in the programs that
use them (no FPU, or g_geo_int: a 387 slower than integer sums - DOSBox's is not, so the harness shows the 387
program unchanged); a turned blit's sine and cosine from gm_sincos. Harness, no FPU: Toriel's fire 77 % of 6.29's
frame time, Asgore's 54 %. Checked against 6.29 as 6.30 (run_630.sh). Next (B): the dust (exact batching where the
retained frame rests; fewer particles drawn under Scenery: Reduced), the tears' and embers' arbitrary scales.

## 6.30 in short
Busy battles and disk pauses on a 386 (engine/NOTES_630.md). A new yardstick: the DOS programs in DOSBox at a fixed
10 M instructions a second (testdata tests/dosmeas.sh, windows in tests/dos-battles.txt, 6.29's numbers in
tests/dos-base629/; the response file @A.TXT gets round DOS's 126-character command line). B: gfx.c (blend tables
only when a blend reads them, turned blits over each row's span and the 32-bit walk for big sprites, souls found by
size first) and natives for specs 072-076 (waving letters; Toriel's, Napstablook's and Asgore's busiest bullets).
A: saves rewritten in place, save-folder files read once, music read 16 KB at a time. Asgore's fire ~46 % (387) /
~65 % (no FPU) of 6.29's frame time, Napstablook's bubbles ~67 / ~73 %, Toriel's fire ~95 / ~98 %, battle entry
724 -> 448 ms; the dust and Napstablook's tears unchanged (B's next round: an exact integer blit set-up for
fractional positions, the dust's draw chain, soft-float motion, the outside test). Checked against 6.29: fchk,
hc 592 in three modes, the busy battles played long, DOS frame dumps.

## 6.29 in short
Mode Y's scrolling ring (VGA 320x200 paged, no vsync) wrote its span and cell lists a plane at a time for the whole
frame; a still picture goes into the page on show, so on the user's PCem ET4000 moving things showed 4-pixel
vertical stripes (some planes new, some old) for up to a refresh. plat_dos.c ring_flush_from now writes bands of
8 rows (RING_BAND), all four planes each (-noringband: the old order). DOSBox: the card's memory the same as 13h
(Snowdin walk, 5 frames) and as the drawn frame (Flowey 386 level, 3 frames, UNDERTAL.EXE and UTNOFPU.EXE). Not
seen on PCem yet (the user has no 386 setup at the moment).

## 6.28 in short
Plain takes the 386 level's attack cuts (ffast.c F386_* from `g_flowey_fast >= 3`): Plain is faster than Lite
everywhere (heavy attacks 34-70 % of Lite's work, knife 97.6 %, soul segments 83.5-99.96 %); the 386 level is Plain
+ the gloves' cheaper numbers. dr.c rests the retained frame in battle rooms when over half its ops change
(Toriel's fire 91.4 % of 6.27's). Lite's heart test cached by instance id. F1 help lines updated. Checked against
6.27: Exact/default/Lite/386 identical pictures and state, Plain's and 386's game = Exact's, hc 592 (default, 386
options), Toriel's and Napstablook's long battles identical. See engine/NOTES_628.md (also: with Scenery: Reduced
the retained frame and -nodr draw some frames differently; the default game does not).

## 6.27 in short
The last Flowey fight's levels renumbered and made cumulative: g_flowey_fast 0 Exact, 1 Fast, 2 Lite, 3 Plain,
4 386 (>= 2 Lite's, >= 3 Plain's, >= 4 the 386 level's; the cfg keeps its words, "low" reads as plain). The 386
level = Plain + 6.25's 386 cuts + three cuts of the heavy attacks (ffast.c F386_*, `-no386cut MASK` turns them
off): 1 what hurts the heart drawn over the kept body, 2 flames and eye shots from unturned copies at 1:2, 4 fading
blasts solid down to alpha 3/8. Heavy windows (tests/heavy-scenarios.txt and B's in clean-tmp) at the 386 level,
% of 6.26's: flytrap 38.5, bombs 49.8, flames 36-42, laser 33.8, mouths 66.5, knife 96.4. Lite and Plain draw
6.26's pictures (fchk, 14 runs, every level by name), 1-5 % faster. The 386 level's game = the Exact fight's
(lchk CMP=game, also -forceskip 3, the 386 options, ut_sdl_pm). hc 592 identical to 6.26 (default, 386 options).
SETUP recommends the 386 level for a 386. Written by session B (clean room) from A's measurements and the user's
wishes; A checked it against 6.26's engine (1a857b4).
Open: Plain is still slower than Lite in the flame and eye attacks (B: give Plain cut 2, next); choppy battles
on a 386 (Toriel's fire 456 K host instructions a frame, Napstablook 230-290 K; tests/battle-heavy.txt); paged
mode (mode Y without vsync) shows vertical bands while scrolling (user's report, pictures pending).

## 6.26 in short
"Check the game files": SETUP's new item and `UNDERTAL -checkdata` (engine/src/datacheck.c: size and CRC-32 of the
five DAT files; its table must change if the converter's output ever does), and the installers' "Check a DOS
folder..." / `--check FOLDER` (SHA-256, the converter's EXPECTED table, plus the DOS programs against the
installer's own). Tested: Linux, DOSBox (the DOS programs and SETUP's screen via UT_SETUP_KEYS / UT_SETUP_DUMP /
UT_SETUP_DUMPCHECK), the frozen Linux installer on the command line and its window under Xvfb. The game itself
is unchanged (battles and the Flowey fight identical to 6.25). The installers were made with installer-update
(the script entry recompiled with Python 3.12.10).

## 6.25 in short (details in dos/README.TXT)
The game-specific speed-ups were rewritten from scratch (clean room, CLEANROOM.md): the same game as 6.24
(every battle and room, the Flowey fight in every mode, frame by frame; the battle HUD letters at 320x240 were
drawn anew), faster in all 57 test windows (instruction counts; not yet timed on the rig), and a new Flowey
fight level "386" (Lite cut further: floweyfast=386, -386flowey). The records of the process (specs, checks,
measurements) are in the private repo's `cleanroom/`.

## 6.24 in short
New proportional speech-bubble font for the 320x240 battle screens. On a 386, faster soul segments of the
last Flowey fight in Plain mode (gloves still 2.7 fps: the slowest part left) and faster battle bullets
(draw_self_border in C). F1 menu cycling fixes. About 30 KB more free memory on 8 MB PCs (big tables are
allocated at first use).

## The user's standing wishes
- **Everything updated and deployed by default.** When a change passes its tests, commit it to `main` and push,
  in both repos, without waiting to be asked: the public repo gets everything that has no game data (engine
  source, the DOS programs, docs, new installers (installer-update) and a GitHub release for each new version:
  the cloud session cannot create releases or tags, so give the user a link to GitHub's new-release page with the
  tag, title and notes filled in, and download links for the files to attach); the private
  fullbin repo gets the full build (the ready-to-play `game/` folder with the data, the same docs and source,
  a private release with the full zip). Keep these docs (HANDOVER.md, README.md, dos/README.TXT) up to date
  with every change.
- Lossy speed-ups only in optional modes (Plain Flowey fight, Scenery: Reduced). The default must play
  exactly like the original. The "Low" mode was rejected.
- In those modes, thinning or simplifying decoration (dust, embers, sparkles) is a wanted trade on a 386: never
  reject such a cut because it looks thinner (the user, 2026-12-08). What can hurt the player stays exact.
- The whole game should run on a 386 (8 MB, no 387 with UTNOFPU). A 486 is already smooth.
- Each new build is added next to the old ones. Never change older released builds.
- Tests run silently (no sound) and headless. Don't wake the user's screen.
- The user is often asleep while work runs: don't stop to ask questions then. Pick sensible defaults and report.
- Keep the user's email and personal details out of anything public.
- Everything we ship must run on other PCs, not only on the machines that built or tested it (the user,
  2026-12-11, after 6.24-6.46's Linux installers needed AVX-512). No build-PC system libraries in bundles; nothing
  compiled for the build CPU (-march=native, x86-64-v3/v4) unless it checks the CPU at run time. Before
  releasing an installer, run installer-update/cpucheck.sh on it (emulated Zen 2 and Nehalem).

## Open ideas / to-do
1. (Done 2026-12-03: engine source in `engine/`.)
2. (Done 2026-12-05: the clean-room rebuild, CLEANROOM.md - 6.25.)
3. Time 6.25 against 6.24 on the PCem rig (386DX-40 with and without a 387; the user felt 6.24's Lite Flowey
   fight slower than a build a few days older: not found in the cloud) and in DOSBox with the 486 profiles.
4. (Done 2026-12-05: the 6.25 installers, repacked from 6.24's.) A change of the installer's code or of the
   converter needs a real rebuild (build_installer.sh) on the user's PC.
5. 386 speed in busy battles. The yardstick is the DOS harness (testdata tests/dosmeas.sh, tests/dos-battles.txt,
   tests/dos-base629/). Done: 6.30 (Asgore's fire 46 / 65 % of 6.29's frame time with / without a 387, Napstablook's
   bubbles 67 / 73 %, battle entry 724 -> 448 ms) and 6.31 (no FPU: Toriel's fire 77 %, Asgore's 54 %). Not moved
   by 6.31: the monster dust (dust24: ~72 / 97 ms a frame, every kill) and Napstablook's tears (nap20t ~27 / 50 ms).
   - 6.32: under Scenery: Reduced one dust particle in four is drawn (the others left out of the draw list;
     -litedust N). dust24 with the 386 options 72 -> 59 / 97 -> 84 ms.
   - 6.33: the dust in C (specs 077-079; under Scenery: Reduced the undrawn particles not made), battle sprites at
     scale 1 with whole numbers, Asgore's sines memoized, far-off turned sprites skipped, a shorter turned walk,
     Asgore's embers drawn one in two under Scenery: Reduced. asg100 127 / 204 ms, dust24 38 / 50, dust24d 59 / 83,
     tor22 32 / 41; Napstablook unchanged (nap20t 27 / 50).
   - 6.34: Asgore's embers made in C (spec 080; under Scenery: Reduced made and drawn one in four), the helix memo
     that hits, the heart's far test in 32 bits, the spear's turned walk jumping empty space, the fade's dithered band
     with rep stosl, gravity straight down without products, integer boxes for turned ops, the waving writer's
     whole-number pens, Toriel's flame sines kept, dr.c's rest rule in battles. asg100 98 / 144 ms, asg100d 69 / 146,
     dust24 34 / 44, dust24d 57 / 74, tor22 30 / 36, nap20t 24 / 41, nap20b 24 / 32. The -nonative differences with the
     386 options are by design (B): spec 039's Lite sine table for obj_waterdivot_test (the states in tundra3A,
     tundra_town, fogroom) and the still text that only the native writer does (spec 035; the 86 picture-only).
   - 6.35: the MERCY button's pieces' Step in C (spec 081; under Scenery: Reduced removed once they can never be seen
     again), the helix's far test from its doubles' bounds, quick_spr's kept half copies, a turned sprite's set-up from
     an integer sine without a 387, the writer's letters with less soft float; Scenery: Reduced: Asgore's embers one in
     eight, his held spear from a kept picture (1/4 degree, whole pixels). asg100 65 / 89 ms, asg100d 69 / 143, dust24
     34 / 40, dust24d 56 / 70, tor22 28 / 33, nap20t 24 / 38, nap20b 23 / 29.
   - A's survey of 49 battle groups (6.34, 386 options): Asriel's first fight ~1 s a frame once his rainbow walls show
     (obj_roundedge), his final form 150-290 / up to 550 ms (obj_afinal_body), Sans's Gaster Blasters up to 173 / 1071
     ms, Glyde, Mettaton EX and NEO, Amalgamate, Lost Soul Toriel/Asgore, Muffet, Undyne the Undying 60-120 ms without
     a 387 at their worst; everything else under 45 ms without a 387. See "6.35 in short".
   - 6.36: Asriel's walls under Scenery: Reduced drawn once a pixel, opaque (spec 082); Sans's Gaster Blasters' quarter
     turns by table, and without a 387 their beams' edges, lines and fills from whole numbers; 64 tint tables; repeated
     stretched rows copied. asr255 278 / 336 ms, asf256 183 / 258, sans95 65 / 105, mex81 62 / 92, neo94 79 / 86, muf56
     44 / 59, undx92 54 / 68; unchanged: gly135 179 / 232, mem85 34 / 95, rip90 59 / 93; default game: asr255d 984 /
     1071, asf256d 171 / 187.
   - 6.37: under Scenery: Reduced Asriel's afterimages thinned and his star trails drawn with integer lines (spec 083);
     without a 387 turns by whole degrees from a table and fractional-height blits set up in fixed point. asr255 184 /
     232 ms, asf256 173 / 214, gly135 179 / 218, mem85 34 / 75; the walls stay opaque under Reduced (B's exact
     composition, f820fdb, was 287 / 345 in asr255, so A reverted it); the default game unchanged (asr255d 984 / 1064).
   - 6.38: in the default game Asriel's walls put together once a pixel (exact under dithered alpha), spec 084 (the ring
     of fire) and specs 085-087 (Mettaton EX's ratings, the bodies of Muffet and Undyne the Undying) in C, tint tables
     by the colours used, translucent turned and dithered blits skipping untouched pixels; Scenery: Reduced: the walls a
     step coarser, the shadings of Mettaton's and Undyne's attacks in rows (not over the HP line and buttons), NEO's
     wings unturned, Undyne the Undying's body from kept pictures. asr255d 984 -> 345 / 1064 -> 408, asf256d 171 -> 96 /
     187 -> 107, asr255 184 -> 145 / 232 -> 203, asf256 173 -> 125 / 214 -> 165, mex81 62 -> 51 / 92 -> 81, neo94 79 ->
     46 / 86 -> 53, undx92 54 -> 46 / 68 -> 60, rip90 59 -> 51 / 93 -> 82 ms.
   - 6.39: spec 088 (Mettaton EX's body) in C, his ratings' title, line strings and wide-line corners kept while their
     inputs are the same, the star trails' lines stepped without a test at each pixel, round 7's tables made at first
     use (64 KB more free at 8 MB); Scenery: Reduced: Asriel's walls every other frame in both fights, his afterimages
     one in two. asr255 145 -> 102 / 203 -> 147, asf256 125 -> 111 / 165 -> 152, mex81 51 -> 49 / 81 -> 79, asf256d 96
     -> 93 / 107 -> 105 ms.
   - 6.40: specs 090-093 (Asriel's walls, stars, trails, afterimages, final form, the writer's \z) and 094-096 (the
     bodies of the Royal Guards, Mettaton's box form and Pyrope) in C; Scenery: Reduced: those bodies' turns of 5
     degrees or less drawn upright, the guards' legs and shoes at scale 2. mtq48 43 -> 27 / 55 -> 38, pyr78 41 -> 27 /
     50 -> 35, bara49 37 -> 32 / 46 -> 39, bara76 37 -> 31 / 47 -> 39, asr255 102 -> 73 / 147 -> 93, asf256 111 -> 97 /
     152 -> 130, asr255d 345 -> 324 / 408 -> 362 ms.
   - 6.41: specs 097-099 in C (Vulkin's cloud and body, Tsunderplane's body, Asgore's body, the purple glow) and spec
     098's quiz answers; Scenery: Reduced: Vulkin's clouds unturned and his face at scale 2, the purple glow in five
     bands, the guards' falchions and Pyrope's feet from kept whole-degree pictures, the answers still with still text.
     bara49 32 -> 25 / 39 -> 32, bara76 31 -> 25 / 39 -> 32, vul77 38 -> 31 / 49 -> 41, mtq48 27 -> 24 / 38 -> 30, pyr78
     27 -> 24 / 35 -> 30, asg100 65 -> 63 / 89 -> 86 ms.
   - 6.42: spec 100 in C (obj_gasterblaster, exactly), the frame recorder rests in a battle whose recorded frames draw
     more than whole ones (rip90), spec 101 in part (obj_mneo_body, obj_mettattackgen), the blend tables made at their
     first use (8 MB: 1932 KB at game start). rip90 50 -> 36 / 82 -> 64, rip90d 49 -> 33 / 80 -> 60, sans95 66 -> 62 /
     106 -> 101, undx92 46 -> 45 / 59 -> 58 ms.
   - 6.43: kept turned pictures (exact, moved by whole pixels where the numbers are exact), the fractional geometry
     without margins on 2^-12 positions, spec 034 (Memoryhead's rows in whole numbers). sans95 62 -> 57 / 101 -> 88,
     mem85 35 -> 35 / 76 -> 69, undx92 45 -> 44 / 58 -> 55, mex81 49 -> 49 / 78 -> 76 ms.
   - 6.44: spec 103 in C (obj_glydeshot), turned blits' row columns by arithmetic, transforms kept by their numbers,
     magnified turned blits walked by spans, pictures too big to keep not recorded again. gly135 181 -> 158 / 220 ->
     189, asf256 97 -> 95 / 130 -> 128, mex81 49 -> 48 / 76 -> 74, asg100d 67 -> 66 / 142 -> 141 ms.
   - 6.45: Asriel's walls and afterimages in the default game by faster exact loops, blits at any scale set up without
     doubles, make_color_hsv in fixed point without a 387, the turned boxes' corners in 64 x 32 bits, the big tables
     made at their first use (8 MB: 1996 KB at game start). asr255d 324 -> 186 / 361 -> 214, asr255 73 -> 65 / 93 -> 83,
     asg100d 66 -> 66 / 141 -> 127, gly135 158 -> 158 / 189 -> 182, asf256 95 -> 95 / 128 -> 124 ms.
   - 6.46: Asriel's walls' uniform rows in a function of their own, the afterimages' dithered runs found by arithmetic,
     the walls' strips in integers without a 387, the stars' integer sines kept by their bits. asr255d 186 -> 164 / 214
     -> 185, asr255 65 -> 63 / 83 -> 78, asf256 96 -> 96 / 124 -> 122 ms.
   - Paused at the user's request after 6.46 (2026-12-10). When work resumes: B's ideas for Asriel's walls (the dot
     loops have no register to spare on the 386; band-rows copied from two rows up were +28 ms), the rest of asr255d
     (164 / 185: obj_asriel_body's Draw in the VM, the writer, the strips' integer set-up), asf256 (96 / 122: atan2,
     sqrt, sin and cos per star a frame; a faster sqrt and skipping two divisions by 20 at distances of 21 or more, each
     ~0.5 ms, not yet checked), Glyde (gly135 159 / 182: ~3.7 ms a frame rebuilding blend tables for new alphas). Memory
     floor: UTNOFPU 1996 KB at 8 MB's game start, with and without the 386 options. Still slow: Glyde (gly135 159 /
     182), Asriel (asr255 63 / 78, asf256 96 / 122, asr255d 164 / 185), Asgore without a 387 in the default game
     (asg100d 66 / 127).
   - Disk side (6.30, A): saves rewritten in place, save-folder files read once, music read 16 KB at a time. Room
     changes and battle starts still cost 0.4-0.7 s on a 386 (image tables, fonts: CPU) plus PCem's disk time.
6. Open the Windows installer's window on real Windows and try a GOG or Windows `data.win` input.
7. (Done 6.29: paged mode's stripes. They were the plane-at-a-time writes into the shown page, not a scroll
   timing effect; fixed by writing bands of rows. To confirm on the user's PCem ET4000.)
8. The Linux installer's numpy 2.5.5 needs x86-64-v2 (SSE4.2), so it cannot convert on older CPUs (Core 2,
   Athlon 64, Phenom II). To reach them, rebuild it with numpy 1.26.x (the Windows installer's: SSE3 baseline)
   and check that the DAT files stay identical (selftest.py, then a real install with the game).
9. Find out whether UNDERTALE's embedded sound effects (data.win's AUDO) are WAV or OGG. If any is OGG, SFX.DAT
   comes out different on CPUs without AVX2/FMA3 (FFmpeg resamples OGG input in float there) and the installer
   refuses to install; the fix would be a CPU-independent path for them (e.g. decode to s16 first), checked with
   the game.
10. A future rebuild of the Linux installer (build_installer.sh, on any PC) must not carry the build PC's libz,
   libstdc++ or libgcc_s: drop them or put in plain x86-64 builds (installer-update/repack_libs.py, after the
   build), then run cpucheck.sh.
