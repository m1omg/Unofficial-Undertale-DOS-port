# UNDERTALE DOS port - engine source (clean-room tree, based on 6.24)

GPL-3.0 (see ../LICENSE). No game content: the engine runs the data the converter
(`../dos/make-data`) makes from your own copy of UNDERTALE.

- `src/`: C runtime: bytecode VM (vm.c, code.c, value.c, inst.c), rooms/steps/collisions,
  renderer (gfx.c, draw.c, dr.c, ffast.c, ega.c), audio (audio.c), GameMaker builtins (bi_*.c),
  game events done in C from `../specs/` (natives.c: the mechanism, its tables empty to start with),
  DOS layer (plat_dos.c), Linux SDL2 test layer
  (plat_sdl.c), software FPU for 386s without a 387 (softfp*.c, nofpu_dos.c), SETUP (setup.c),
  save converter (saveconv.c).
- `fonts/`: low-res font sources; `mkfont.py` writes `src/lrfont.h` (run it after editing a font). There is no HUD
  font (fnt_curs) yet: until one is drawn from `../specs/font-hud.md`, the HUD uses the half-size glyphs.

## Build
    cd src
    make sdl                       # ./ut_sdl, Linux test build (gcc, pkg-config, SDL2 dev files)
    make dos DJGPP_DIR=/abs/path/to/djgpp OUT=../out        # UNDERTAL.EXE + SAVECONV.EXE
    make dos-nofpu DJGPP_DIR=/abs/path/to/djgpp OUT=../out  # UTNOFPU.EXE
    make dos-compact DJGPP_DIR=/abs/path/to/djgpp OUT=../out  # 4 MB variants in ../out/4MB
    make dos-package DJGPP_DIR=/abs/path/to/djgpp OUT=../out  # all four runtimes in ../out
The DOS build needs a DJGPP cross compiler (gcc 12.2 was used, i586-pc-msdosdjgpp) and
CWSDPMI's CWSDSTUB.EXE at `../tools/cwsdpmi/bin/` (see the Makefile). Give DJGPP_DIR as an
absolute path without spaces. The executable must match a GAME.DAT made by the same version's
converter (shared opcode set: src/opcodes.h <-> make-data/opcodes.py).

Run the SDL build with `./ut_sdl -data /path/to/dos-data` (options are in main.c).

## Low-memory DOS build

The standard build targets 8 MB or more. The experimental compact build targets
4 MB of physical RAM with a writable disk for CWSDPMI paging. Use the same
verified DAT files for both.

`make dos-package` keeps the compact pair as `UT4FPU.EXE` and `UT4NOFPU.EXE`
alongside the standard programs. Copy the five EXEs and `PLAY4.BAT` from
`../out` into the release folder with `PLAY.BAT` and `SETUP.BAT` from `dos/`.
The separate `../out/4MB` build uses the original program names and its own
launcher. Copy that build into a separate folder if you use it.

Run `PLAY4.BAT` to select the 386 settings. On a PC without
a math coprocessor, `PLAY4 NOFPU` starts the software math build directly.
Use `PLAY4 NOFPU -nosound` to avoid loading sound effects. Starting the EXEs
directly still gives access to the regular profiles.

## Regression checks

From the repository root, compare two Linux SDL builds with the same private
data. The test uses disposable save folders and compares every frame and game
state in each scenario.

    python3 -B engine/tests/compare_frames.py /path/to/old/ut_sdl engine/src/ut_sdl /path/to/dos-data

Check the portable square root without game data.

    gcc -O2 -ffp-contract=off engine/tests/test_sqrt.c engine/src/pmath.c -lm -o /tmp/ut-test-sqrt
    /tmp/ut-test-sqrt
