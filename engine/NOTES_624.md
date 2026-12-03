# UNDERTALE DOS 6.24 - work notes (2026-12-03, Claude)

Same tree as 6.23 (w386k19); 6.23's sources are in base622 + the 6.23 diff (NOTES_623.md), its executables in w6/.
Builds: w7 (first soul changes), w8 (+ the cover fix, the book master), w9 (+ gm_sincos), w10 (+ the book native's
find_object cached), w11 (+ the bubble limit, the moved text boxes, draw_self_border), w12-w14 (+ '#', quiet stats,
fd_sincos in upd_from_sd), w15 (+ the new tables made at their first use, the scaled-text cache compiled once), w16
(+ the scaled-text cache's scratch a picture of the text's box, not a screen: no 77 KB kept), w17 = out624: the
release (+ the last fight's tables made at their first use: fl_sh, glt_s, the gloves' sine tables - 52 KB; Linux twin
bin/ut_sdl_f14 = bin/ut_sdl_624).

## What the user asked for (after 6.23)
- "A better lores font" - answered (AskUserQuestion): the speech bubbles; readability first (letters may be wider and
  spaced differently, as long as the text stays inside the bubble).
- "Its not just the knifes that are slow on 386 btw but the whole souls subsections" (smooth on a 486).
- Keep the speaker muted: every test runs headless without sound (-nosound, SDL dummy audio, the rig's own audio
  capture only).

## Speech-bubble font (gfx.c lr_bubble_*, natives2.c writer_text, fonts/plain.txt "reg" forms)
- fonts/plain.txt: 94 new "reg" glyphs (proportional, 1-5 px; caps rows 0-6, x-height 2-6, descenders 7-8), after the
  old forms (which stay: the narrow fallback and everything that is not a writer's letter). mkfont.py: the reg form
  kind (wide = 3), comments allowed between glyphs, LrFontDef.reg.
- Layout: natives2.c writer_text() walks the writer's whole originalstring as gml_Object_OBJ_WRITER_Draw_0 walks the
  typed part (checks in its order: & then ^ then \ then / or % or a letter; SCR_NEWLINE; myx > writingxend; typer 18's
  shifts; fnt 8/9 spacing), every letter with its pen (myx, myy as when it is drawn).  NULL (6.23 drawing) for vertical
  text, not English, non-ASCII, \C \M \T \z \* \>, '%'.  Kept per writer (2 slots) by the text and its numbers.
- gfx.c lrb_line(): per line, letters 1 px apart, words 4 (else 3) apart, from the first letter's cell; the right limit
  R = max(last cell's end - 2, the last letter's old plain form's right edge) - "Part Of A Complete Breakfast"'s bubble
  has its edge ON the last cell's last pixel (the cell end - 1 touched it; the old-ink rule alone squeezed "En guarde!").
  If too wide: up to 3 letter kinds (lrb_order) take their plain forms, then words 2 apart; else the whole text is drawn
  as 6.23 drew it (so Mettaton's 8-half-pixel capitals mostly stay as they were).
- The letter is found by the writer's pen (myx, myy - exact doubles) with a hint (the next letter); its character must
  match.  Drawn: TX_ENTRY turns the one-letter string into LR_ESC, 0x10 + form, the shift (two nibbles + 1), the letter
  (all control characters but the letter: fonts have no glyphs for them); gfxtext.h decodes it (lr_draw_form).  The
  shift is from where THIS draw would put the letter: the letters keep their row (shake up/down) but not the shake
  sideways (1-px gaps).  Shake 43 draws at myx + 10: WrText.xoff.
- dr.c text_box: the box MOVED by the shift (w9 widened it by |shift|: a bubble's letters' boxes covered much of the
  screen, the retained frame drew far more again - rig s33 draw 41 -> 66 ms).  natives2.c writer memo key: + g_lr_text |
  g_lr_bubble << 1.  writer_text: the last call's answer for the same writer, frame and string object (no compare of the
  text for every letter).
- -oldbubblefont: 6.23's letters (hc: 591/591 identical to 6.23 with it).

## Soul segments (386DX-40 rig, Plain; per-object profiles chk/soulsop/*/LOG.TXT)
- Rig windows (with -fasttext 1, the rig's typing=fast; chk/souls.sh): knife p1 2850-3150, glove p2 2175-2475, shoe p3
  2390-2690, book p4 2350-2650, pan p5 2075-2375, gun p6 2300-2600 (the shots are by time: SHOTS set per window).
  (chk/souls/g2p of the first try at 2300-2600 was within the glove too; the shots at 45-100 s showed earlier frames.)
- natives.c: (nat_book_master_draw first called find_object() every frame - a search by name through ~1700 objects,
  ~9 ms of a 386's skipped frame in the book segment, rig souls8 b4p 3.5 fps; cached in w10)
- natives.c: nat_master_draw also in darkmode 2 (the soul segments' black: ossafe_fill_rectangle(-20,-20,700,500) at the
  current alpha) - drawn on skipped frames too (prim_rect tells ffast.c of the full-screen cover: without it Lite's
  pictures differed from 6.23's); nat_musicnote_step (fd_sincos); nat_wordbullet_draw; nat_book_master_draw (con 0,
  the heart already inside its box: else the VM); the knife step's compares (clearly-false ones as one 387 compare,
  type 0 from its bits); the glove step reads ids from memory (dbl_get_int).
- gfxtext.h stc_text (Plain only, the fight room): a scaled, unrotated, opaque one-line text drawn once at its
  whole-pixel position into a scratch screen, its pixels kept (32 entries); 1833 put / 11 drawn in the book segment.
- bi_core.c gm_sincos: sin and cos of one argument from the memo or one fd_sincos (collide.c bbox_fp: turned boxes).
- Checks: lchk (state vs 6.23 exact, 7 phases still/walk, 4500 frames): Plain, Lite, Exact 14/14 each; fhcmp
  (pictures + state, every frame, -fasttext 1): Exact all phases identical, Lite all phases identical, Plain identical
  but phase 4's pictures (the cache); DOSBox: DOS 6.24 = DOS 6.23 in every frame's full state, phases 1-4, Plain
  -forceskip 3 -stategame.
- Found, not changed: DOS and Linux builds differ in some instance's variables from frame ~1107 of the fight (rng and
  globals equal throughout) - 6.23 the same (the same hashes): a floating-point difference x87 / SSE somewhere.

## F1 menu fixes (old bugs, 6.22 too)
- Battle text cycled (g + 4 + dir) % 4 over three modes: a fourth value read past btext_name (garbage or a crash).
  Snow, Still text and Typing the same (their names guarded, but the value 3 acted as another mode). Now % 3.

## Battles / Snowdin
- chk/battles8.sh: Snowdin battle groups 36 (Snowdrake + Jerry), 33 (Snowdrake), 31 (Chilldrake) first enemy turn
  (frames 1240-1400 with typing fast), 30's menus; Snowdin town r:room_tundra_town 1000-1500; 6.23 (w6) vs w9.

## Battles (w11)
- natives3.c: the script draw_self_border (= draw_self_border_true(0, 0), most border-clipped battle bullets, every frame):
  its ten instance variables and the draw_sprite_part call in C (hashes A03D379D / 0304040D checked); all 255 battles'
  pictures and state identical to without it.  (Script calls counted over the 255 battles: control_check 4 a frame,
  control_check_pressed 2, ossafe_fill_rectangle 3, control_update 1 - tiny scripts, ~1% of a 386 frame: left.)
- bi_core.c gm_sincos (bbox_fp of turned bullets: the claws) - see above.

## Memory (8 MB PCs) - found by Snowdin's town without a 387 (rig: 17.3 -> 16.2-16.3 pictures a second in w9/w11)
- The program grew by ~40 KB (code ~25 KB, static tables ~16 KB); without a 387 its free memory at the start went
  2584 -> 2520 KB (DOSBox 8 MB; the caches' budgets are at their minimum either way: 1331 KB pictures), and the town's
  foreground tile layers were made again more often (fg_group, runs_scan, blk_from_runs, zlib_inflate up; the same disk
  reads).  w15: writer_text's cache, the scaled-text entries made at their first use (calloc), lrb_layout's pens on the
  stack, stc_text out of the text template (one copy): 2584 KB again (387 build: 2776 KB as 6.23).
- inst.c upd_from_sd: fd_sincos (one reduction) for hspeed/vspeed from speed and direction (387 build): DOSBox, nine
  battles and four fight phases - DOS 6.24 = DOS 6.23, every frame's full state.
- w15 still 16.3 (and 19.2 with a 387) with 6.23's free memory, so not the memory.  Rig profile w6 vs w15 (no 387):
  the extra time is the town's foreground layers (fg_group, runs_scan, blk_from_runs, rows_runs_unit, big_move: ~100 ms
  over the window), in two drawn frames (1246, 1342: 19 -> 91 ms, 18 -> 95 ms) - layers built or slid at the drawn
  frames where the view leaves the tile cache's area, so where they happen depends on which frames were drawn.  With
  -debug (rig, no 387): w6 15.5, w16 17.1 pictures a second - both 2 layer builds, free memory 2784 KB, the guard 1 / 0
  times: the order flips with a small change of timing.  Over 2000 frames (1000-3000): w6 25.2 / 24.4, w16 25.2 /
  24.2.  So the short walk's +-1 picture a second is the frame pattern, not a regression.  (draw.c fg_low_cap: two
  layers only while the free memory stays ~154 KB above the guard's - why memory was the first suspect.)
- w16: stc_text's scratch is malloc'd for the text's box (+ margin) and freed: no screen-sized buffer (77 KB) kept
  after the fight's first scaled text.  Pictures and state identical to w15 (Plain phase 4, 320x240 and mode Y).
- w17: collide.c fl_sh (19.5 KB), natives.c glt_s (16 KB) and the gloves' s6/s12/ok tables (17 KB) made at the
  first use (calloc/malloc; without memory: flite_hit -1 = the usual test, the glove step's non-table branch - the
  same values; gl_sincos fd_sincos).  Sizes (text+data+bss, no 387): w6 1841648, w16 1865712, w17 1811952 bytes;
  DOSBox 8 MB free memory: UTNOFPU 2648 KB (6.23 2584), UNDERTAL 2840 KB (6.23 2776).  Checks: fight phases 1-6, Lite
  and Plain, every frame's picture and state: bin/ut_sdl_f14 = bin/ut_sdl_624; DOSBox Plain phases 1-4: DOS w17 =
  DOS 6.23 full state.

## The release (w17) on the rig (386DX-40, one run each)
- Souls, Plain, with a 387 (6.23 -> w17): knife 4.1 -> 4.8, glove 2.7 -> 2.7, shoe 6.2 -> 7.6, book 5.9 -> 7.6 (w10
  6.9: the scaled-text cache's small scratch, w16), pan 6.4 -> 6.6, gun 16.9 -> 17.3 (chk/souls17.out).
- Battles with a 387 (6.23 -> w15 -> w17): s36 6.6 -> 7.4 -> 8.0, s33 7.0 -> 7.3 -> 7.6, s31 7.6 -> 7.9 -> 8.1, m30
  10.8 -> 10.6 -> 10.7 (chk/final15.out, chk/bat17.out).
- Snowdin town (1000-1500): with a 387 19.4 (6.23) / 19.2 (w15, w17); without 17.3 / 16.3 (w15) / 15.6 (w17); with
  -debug, without a 387: 15.5 (6.23) / 17.1 (w16) / 15.5 (w17) - see above: the frame pattern.
- Regression of w17's twin bin/ut_sdl_f14: hc vs bin/ut_sdl_624 (w16's twin) 591/591 identical; lchk Plain, Lite,
  Exact 14/14 each (chk/final14.out); fight phases 1-6 Lite and Plain pictures + state identical to w16's twin.
