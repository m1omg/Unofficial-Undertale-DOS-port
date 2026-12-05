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
The DOS build needs a DJGPP cross compiler (gcc 12.2 was used, i586-pc-msdosdjgpp) and
CWSDPMI's CWSDSTUB.EXE at `../tools/cwsdpmi/bin/` (see the Makefile). Give DJGPP_DIR as an
absolute path without spaces. The executable must match a GAME.DAT made by the same version's
converter (shared opcode set: src/opcodes.h <-> make-data/opcodes.py).

Run the SDL build from a folder with the DAT files: `./ut_sdl` (options are in main.c).
