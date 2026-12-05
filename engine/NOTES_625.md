# UNDERTALE DOS 6.25 - work notes (2026-12-05, Claude)

6.25 is the clean-room engine (CLEANROOM.md). Its `src/` is the 6.24 tree with every game-specific speed-up
(the C versions of game events and scripts, 6.24's natives*.c) taken out, and new ones written from written
specs by a session that never saw the old code. The specs and the checking records are in the private repo
(undertale-dos-port-fullbin, `cleanroom/`). NOTES_623.md and NOTES_624.md describe the old engine.

## Builds
- `make sdl` (Linux test build), `make sdl-portable` (ut_sdl_pm: the reference UTNOFPU.EXE is compared with bit
  for bit; it must link: no C-library maths call that portable.h does not map), `make dos OUT=../out`,
  `make dos-nofpu OUT=../out` (DJGPP gcc 12.2 from andrewwutw/build-djgpp v3.4 and CWSDPMI 7b's CWSDSTUB.EXE in
  `../tools`, see README.md).
- fixed.h `UT_INT_DBLOPS`: integer versions of some double comparisons, conversions and floors (the same
  results); on only in the no-FPU program and ut_sdl_pm, where every double operation is a software routine.
- The no-FPU program has no x87 instruction: none in the compiler's assembly of any source file
  (`make nofpu-asm`), and it links the same C-library members as 6.24's.

## Checks against 6.24 (Linux builds; 6.24 with all its speed-ups on)
- Every battle (255) and every room walk (592 runs), game state and picture hash every frame: identical in the
  default game, with -stilltext 2, -lite and the 386 options (-snowlite -stilltext 1 -fasttext 1 -lite), the
  battle text Reduced on both sides. With the default fonts only the battle HUD line differs (x 15-201,
  y 201-208 at 320x240): its letters (fonts/hud.txt) were drawn anew from their measurements.
- The last Flowey fight, phases 1-7 still and moving (14 runs, 3400 frames), every instance's state and the
  picture every frame: the same in Exact, the default (with and without -forceskip 3), Lite (with and without
  -forceskip 3), Plain, and Lite/Plain with the 386 options. ut_sdl_pm against 6.24's ut_sdl_pm: the same.
- The "386" level (new): its game (frame, room, random state, globals, instance count) the same as 6.24's Exact
  fight in every run, also with -forceskip 3, with the 386 options and in ut_sdl_pm.

## Speed (callgrind instructions in 57 scenario windows, % of 6.24's speed)
All at or above 6.24: battles 102-107, rooms 101-130 (fogroom 100.8, snowpuzz 119, snowpush with the 386
options 130), the Flowey fight's default 122-141, Plain 119-174, Lite 128-175; the 386 level against 6.24's
Lite: the book soul 167, the gun soul 210-220. Not yet timed on the PCem rig.

## The 386 level (floweyfast=386, -386flowey; F1 cycle Exact, Fast, Lite, 386, Plain)
Lite plus: the book's flying words drawn from kept pictures at whole pixels (Plain's scaled-text cache), turned
sprites over 96 px drawn in 4x coarser angle steps (the gun: its place and collision stay exact), and the
gloves' turning from cheaper numbers (within 2^-15 px). Tried and left out (slower in practice): keeping the
TV's picture and the book's page columns between pictures. The pans stay drawn every frame: they can hurt the
heart. g_flowey_fast: 0 Exact, 1 Fast, 2 Lite, 3 386, 4 Plain (Plain was 3 in 6.24; the cfg stores words).
