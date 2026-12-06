# UNDERTALE DOS 6.27 - work notes (2026-12-06, Claude)

6.27 is 6.26 plus four commits of the clean-room session B (ffast.c, main.c, natives.c, options.c, setup.c/h),
made from session A's measurements of the last Flowey fight's heavy attacks and the user's wishes.

## The Flowey fight's levels
`g_flowey_fast`: 0 Exact, 1 Fast, 2 Lite, 3 Plain, 4 386 (6.25-6.26: 3 was 386 and 4 Plain). Each level has what
the one before has: `>= 2` Lite's rules, `>= 3` Plain's, `>= 4` the 386 level's. The cfg stores words
(floweyfast=on|lite|plain|386|off; "low" reads as plain), so old files keep working. Switches: -liteflowey,
-plainflowey (-lowflowey), -386flowey, -exactflowey; -no386cut MASK (test) turns the 386 cuts off.

## The 386 level (Plain and)
- 6.25's cuts: the gloves' cheaper numbers (spec 024, natives.c); Plain already has the coarser angles of big
  turned sprites and the scaled words as kept pictures.
- F386_HOLD (1): what hurts the heart (descendants of obj_floweybullet_parent with a collision event against
  obj_vsflowey_heart, and no Draw event of their own; also the flytrap's two objects, which only draw) is held
  back and drawn over the kept body. The body then stays kept through the flytrap, flame, bomb and beam attacks.
- F386_FLAME (2): flames and eye shots at exactly 1:2 from their unturned copies (Lite's way).
- F386_BLAST (4): a fading blast drawn solid down to alpha 3/8, then dithered as before.

## Checks (Linux builds)
- Against 6.26's engine (1a857b4): Exact, default, -forceskip 3, Lite, Lite -forceskip 3, Lite with the 386
  options, Plain -forceskip 3 and Plain with the 386 options: whole state and picture every frame, 14 runs each,
  identical; the portable build (Lite -forceskip 3) too. hc (every battle and room walk) identical in the
  default game and with the 386 options.
- The 386 level's game (frame, room, random state, globals, instance count) the same as the Exact fight's in all
  14 runs: plain, -forceskip 3, the 386 options with -forceskip 3, and ut_sdl_pm.

## Speed (callgrind host instructions; heavy windows with -forceskip 3)
386 level against 6.26's 386 level: flytrap 38.5 %, bombs 49.8 %, flames 36.2 % / 42.2 %, laser 33.8 %, mouths
66.5 %, knife 96.4 %. Lite 94.7-99.8 % and Plain 97.4-99.9 % of 6.26's in every Flowey window. Plain is still
slower than Lite in the flame and eye attacks (its 1/16 size steps put them at 1:2, where the exact blitter turns
them); the next step gives Plain cut 2.
