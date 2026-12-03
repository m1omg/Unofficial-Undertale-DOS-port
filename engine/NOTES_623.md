# UNDERTALE DOS 6.23 (2026-12-03, Claude) - work tree w386k19

Base: w386k18/src (6.22, rebuilt here byte-identical to outc1).  Toolchain: Steam Undertale/dos_port/tools (DJGPP gcc 12.2;
`tools` here links to it).  Paths with spaces: pass `DJGPP_DIR=<Steam>/Undertale/dos_port/tools/djgpp/djgpp`
to make (the Makefile's abspath breaks on a space in the folder name).  Builds: `make sdl`, `make dos OUT=../out`,
`make dos-nofpu OUT=../out`, `make sdl-portable`.  Package: package_623.sh -> Steam Undertale/dos_port_fast_6.23/out_fast.

## Changes (src)
- gfx.c: soul sprites at half size from 2x2 blocks (soul_is / soul_half_fill in half_get; the list soul_names); squeezed
  320x200 battles (g_w200_glyph 2): soul_rows_moved puts the heart's rows on shown rows, dropping the rows most like a
  neighbour.  -nosoulhalf (test) gives 6.22's picture.  gfx.c UT_GFXLOAD log names the sprite (test).
- Low removed: ffast.c g_flowey_low_rows always 0 (its 100-row present and half-row drawing stay in the code, unused);
  value 3 is Plain (floweyfast=plain, -plainflowey; "low"/-lowflowey read as Plain).  options.c / setup.c texts; SETUP's
  recommendation: Plain on a 386, Lite on a 486 below 50 MHz.
- Plain (g_flowey_fast 3) in ffast.c: plain_frame_mask (animation frames), rotation quanta 22.5/4/2 degrees, sizes in
  1/16 steps (not the vines), bg_kind 3 for obj_venus_pl/_bg and obj_floweynukesplosion (held back: they sat at depths
  7 and 0 inside the body and broke its kept run - the body was redrawn every drawn frame); draw.c ffast_post draws them
  after ffast_post_end (on top; ffast_post_ontop).
- natives.c: obj_6knife Step (type 0), obj_mouthball_s Step (dont != 1).  natives3.c: obj_readable/obj_readablesolid Step
  (early out unless myinteract 1/3), obj_time End Step (early out unless canquit 1), divot sway from a table with g_lite
  (reduced scenery: lossy, the divots only drift).  New natives3 entries go at the END of tab[] (entries 0-3 are checked
  by index).
- main.c test switches: -objtrace N (objects alive every N frames, stdout), -statestdout (STATE lines to stdout - DOS
  LOG.TXT), UT_GDUMP=FRAME (globals and global arrays dumped), -nosoulhalf.

## Checks (Linux, chk/*.sh; scratch in the session scratchpad)
- hc.sh (255 battles + every room, state + picture hash every frame) 6.22 vs w6 -nosoulhalf: 591/591 identical, 633513 pictures.
- fchk.sh (Flowey fight phases 1-7, still/walk; Exact pictures+state, Fast/Lite state) 6.22 vs w6 -nosoulhalf: 42/42.
- lchk.sh (Lite/Plain state against Exact, phases 1-7, also -fasttext 1 / -forceskip 9 with REFX): 14/14 each.
- Natives against -nonative: knife (phase 1), mouthball_s (phases 2 3 4 7): full state and pictures identical; portable
  build (ut_sdl_pm, = UTNOFPU) too.
- DOS vs Linux: with the same settings the game state matches (DOSBox, -statestdout).  NB: the rig's rig_base.cfg has
  typing=fast, which changes the fight's attack timeline - Linux traces must use -fasttext 1 to match the rig.

## Rig (PCem 386DX-40 + 387, ET4000 ISA16, 8 MB, MS-DOS 6.00, mode Y, rig_base.cfg; chk/rig.sh; -prof on)
Windows on the rig's timeline (typing=fast): flytrap + mouths p2 1550-1670, mouths p2 1300-1540, bombs p6 1290-1420, knife
p1 2850-3150.  Snowdin r:room_tundra_town 1000-1500.  Results: see the 6.23 README entry and the final report.

## Rig results (pictures/s, game steps/s), 6.22 Lite -> 6.23
| window | 6.22 Lite | 6.23 Lite | 6.23 Plain |
|---|---|---|---|
| flytrap + mouths p2 1550-1670, 387 | 1.1 (11.5) | 1.1 | 3.0 (25.9) |
| same, no 387 (UTNOFPU) | 1.0 (10.2) | - | 3.1 (21.8) |
| mouths p2 1300-1540, 387 | 2.0 (20.0) | - | 3.0 (25.7) |
| bombs p6 1290-1420, 387 | 3.2 (22.8) | - | 4.8 (26.0) (w5) |
| knife soul p1 2850-3150, 387 | 2.6 (26.1) | 3.5 (26.3) | 4.1 (26.5) |
| same, no 387 | 2.9 (21.6) | - | 4.2 (21.6) |
Snowdin town r:1000-1500: no 387 + Reduced 14.1 -> 17.3; 387 + Full 18.9 -> 19.3 (w3; later builds change only the fight).
Profiles: chk/<tag>/<run>/LOG.TXT (-prof categories) and prof.txt (rigprof.py with the build's *_syms.exe).
Left in the flytrap window (Plain): the scripts (10.6 ms a step: flies, flytrap alarms, mouth balls, mouths' Draw on skipped
frames) - natives for those are the next step; the knife soul: the present (62 ms a drawn frame: the whole screen changes).
