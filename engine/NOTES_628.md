# UNDERTALE DOS 6.28 - work notes (2026-12-06, Claude)

6.28 is 6.27 plus two commits of the clean-room session B and new help text in the F1 menu.

- **Plain takes the heavy attacks' cuts** (ffast.c F386_HOLD / F386_FLAME / F386_BLAST now apply from Plain up,
  `g_flowey_fast >= 3`; still switchable with -no386cut). Plain's per-sprite rules were trimmed (frame mask per
  image, no multiplication in the 1/16 steps, one angle-step rule, the held objects marked in the body table). The
  386 level is now Plain + the gloves' cheaper numbers (spec 024). Plain against Lite (host instructions): flytrap
  39.8 %, mouths 70.0 %, bombs 51.0 %, knife 97.6 %, flames 36.8 / 42.6 %, laser 34.4 %; soul segments 83.5-99.96 %.
- **collide.c:** Lite's heart test keeps its shapes in slots by instance id instead of by address (the same
  shapes, rebuilt less often).
- **dr.c, battle rooms only:** the retained frame rests (draws at once for a while) when more than half its ops
  change (was two thirds): Toriel's fire (t22_1260) 91.4 % of 6.27's; the other battle windows unchanged. Applied
  everywhere, the room sweep with the 386 options showed one picture different (fire_core_laserfun frame 515):
  with Scenery: Reduced (-lite) the recorded and the direct frame differ in places (A, 2026-12-06: in that walk
  with the 386 options, frames 40-58 and 515-899 differ between default and -nodr; with the default options none).
  The default game is unaffected; the rule stays limited to battle rooms.
- **F1 menu:** Plain "Lite, simpler attacks, body kept", 386 "Plain, and cheaper glove turning".

## Checks (against 6.27, 145f4d8)
Exact, default, -forceskip 3, Lite (also -forceskip 3 and the 386 options) and the 386 level (-forceskip 3, the
386 options): whole state and picture every frame, 14 runs each, identical; the portable build too. Plain's and the
386 level's game against the Exact fight (lchk CMP=game), 14 runs each, plain, -forceskip 3, the 386 options, and
ut_sdl_pm. hc (every battle and room) identical in the default game and with the 386 options; Toriel's and
Napstablook's battles played longer (inputs/fightloop.txt, actloop.txt) identical.

## Battles: what costs (for the next steps)
Toriel's fire (~93 blt_minihelix a frame) and Napstablook's tears: the bullets' own events are a few lines each
(blt_minihelix Step: hspeed = sin(h / 5) * 8, negated when r == 0, h += 1); the cost is the engine's per-bullet
work: drawing each small sprite (~1.5 K host instructions), the retained frame's bookkeeping, motion, collision and
bounding boxes. Handlers for those events would save ~8 %. Napstablook's speech bubbles: the waving letters
(`shake` > 38) are drawn by the VM (spec 035 leaves them to it): a handler for that branch would pay in every
battle with a speech bubble.
