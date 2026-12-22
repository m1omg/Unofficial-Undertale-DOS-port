# Repository Guidelines

## Project Structure and Game Data

Read `HANDOVER.md` for current constraints and `CLEANROOM.md` before changing game-specific handlers.

- `engine/src/` contains the GNU C99 runtime, including the VM, renderer, audio mixer, and DOS and SDL2 platform layers.
- `engine/fonts/` holds editable low-resolution glyphs.
- `dos/` contains packaged executables, batch files, and manuals. `dos/make-data/` holds the Python converter, installers, and installer tests.

**Keep game content private.** Use your own UNDERTALE installation. Never commit or attach game archives, generated DAT files, music, `CREDITS.TXT`, decompiled scripts, or screenshots of game assets.

## Build and Run

Run commands from the repository root. The Linux build requires GCC, pkg-config, and SDL2 development files. For converter dependencies, see `dos/HOW-TO-PLAY.TXT`.

```sh
make -C engine/src sdl
python3 dos/make-data/make_dos_data.py --game /path/to/Undertale --out ../dos-data
engine/src/ut_sdl -data ../dos-data -checkdata
```

Confirm all five files report `IDENTICAL` during conversion. The last command verifies the installed files. Omit `-checkdata` to play locally.

For DOS, configure DJGPP and CWSDPMI as described in `engine/README.md`. Run `mkdir -p engine/out`, then `make -C engine/src dos dos-nofpu OUT=../out` to build both runtime variants and the save converter.

## Coding Style and Generated Files

Indent C and Python with four spaces. Use `snake_case` for functions and variables, `UPPER_CASE` for constants, and opening braces on the same line in C. Follow nearby code and review GCC’s `-Wall` warnings.

After editing fonts, run `python3 engine/fonts/mkfont.py`. After changing VM opcodes, run `python3 dos/make-data/opcodes.py engine/src/opcodes.h` and regenerate matching game data.

## Testing

Run `python3 -B dos/make-data/test_installer.py` for Python `unittest` checks without game data. Name new methods `test_<behavior>`. No coverage threshold is configured.

For engine changes, compare frame hashes before and after using the same saves and seed.

```sh
engine/src/ut_sdl -data ../dos-data -headless -nosound -seed 1 -frames 120 -fhash 1
```

Preserve default gameplay and rendering. For native handlers, repeat the affected scenario with `-nonative` and compare results.

## Commits and Pull Requests

Prefix subjects with the affected area (`Engine:`, `HANDOVER:`) or `UNDERTALE DOS <version>:` for releases. Describe the observable change. In pull requests, link relevant issues, list tested builds and results, and include before-and-after frame timings for performance changes.
