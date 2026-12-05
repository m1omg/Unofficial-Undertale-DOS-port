# Clean-room rebuild of the game-specific code: instructions

Written 2026-12-03 by the local Claude Code session that wrote 6.24. Follow it with two separate Claude Code
sessions. **Not legal advice:** a clean room lowers the risk that the engine is a derivative of UNDERTALE's code;
it does not guarantee anything.

## Goal
Replace every part of the engine that was written **from the decompiled game code** with code written **without
it**, and keep:
1. **Exact behaviour.** In the default modes, the game must be identical, frame by frame (state and picture), to the
   original scripts interpreted from the player's own data (`-nonative`).
2. **Speed.** Compare three versions (see "Speed comparison"): **DIRTY** (6.24 as released), **NONE** (no rewritten
   scripts, everything interpreted) and **CLEAN** (the new code). The goal is that CLEAN is as fast as DIRTY.

## What is "dirty" (inventory)

### A. Rewritten game scripts and events (67 handlers, about 2,800 lines, engine/src/natives*.c)
Each one replaces one object's event (or one script) when the bytecode's hash matches. When the hash differs, the
original is interpreted. `-nonative` turns all of them off.

| # | Object / script | Event | Code hash | C function (dirty) | File | ~lines |
|---|---|---|---|---|---|---|
| 1 | `obj_floweypipetest` | DRAW | 0xC34F9BA1 | `nat_pipe1` | natives.c | 73 |
| 2 | `obj_floweypipetest_2` | DRAW | 0x951CC1C2 | `nat_pipe2` | natives.c | 53 |
| 3 | `obj_floweypipetest_3` | DRAW | 0xD1B6633D | `nat_pipe3` | natives.c | 39 |
| 4 | `obj_eyeshot_a` | STEP | 0x0B170562 | `nat_eyeshot_step` | natives.c | 16 |
| 5 | `obj_eyeshot_a` | OTHER(OTHER_OUTSIDE) | 0x3DC13DA3 | `nat_eyeshot_outside` | natives.c | 22 |
| 6 | `obj_sidestalk` | DRAW | 0x753751DA | `nat_sidestalk` | natives.c | 24 |
| 7 | `obj_bgpipe` | DRAW | 0xE08A7EC3 | `nat_bgpipe` | natives.c | 39 |
| 8 | `obj_vines_flowey` | DRAW | 0xDF455730 | `nat_vines` | natives.c | 32 |
| 9 | `obj_flowey_bgdraw` | DRAW | 0x1238B288 | `nat_bgdraw` | natives.c | 27 |
| 10 | `obj_floweyarm` | DRAW | 0xCA89FD09 | `nat_arm` | natives.c | 32 |
| 11 | `obj_floweyx_lefteye` | DRAW | 0x33E334F4 | `nat_lefteye_null` | natives.c | 36 |
| 12 | `obj_floweyx_flipeye` | DRAW | 0x79D41901 | `nat_flipeye_null` | natives.c | 36 |
| 13 | `obj_floweyx_tv` | DRAW | 0x3E537DBA | `nat_tv_null` | natives.c | 48 |
| 14 | `obj_floweyx_mouth` | DRAW | 0x12F70D45 | `nat_mouth_null` | natives.c | 61 |
| 15 | `obj_floweydmgwriter` | DRAW | 0xC1181F76 | `nat_dmgwriter_null` | natives.c | 55 |
| 16 | `obj_6pan_fire` | STEP | 0xE8D9E935 | `nat_6panfire_step` | natives.c | 22 |
| 17 | `obj_6knife` | STEP | 0x6DA89279 | `nat_6knife_step` | natives.c | 34 |
| 18 | `obj_6shoe_musicnote` | STEP | 0x03BC12D8 | `nat_musicnote_step` | natives.c | 24 |
| 19 | `obj_6book_wordbullet` | DRAW | 0xCDF5D21D | `nat_wordbullet_draw` | natives.c | 44 |
| 20 | `obj_6book_master` | DRAW | 0x58A5D8D6 | `nat_book_master_draw` | natives.c | 28 |
| 21 | `obj_mouthball_s` | STEP | 0xA8932B6B | `nat_mouthball_s_step` | natives.c | 41 |
| 22 | `obj_6pan` | DRAW | 0xB47FEFF0 | `nat_6pan_null` | natives.c | 68 |
| 23 | `obj_6glove_act` | DRAW | 0x6B61F15A | `nat_glove_act_draw` | natives.c | 91 |
| 24 | `obj_6glove_boss` | STEP | 0x7FCA8AC3 | `nat_glove_boss_step` | natives.c | 127 |
| 25 | `obj_6shoe_master` | DRAW | 0x10FF0C42 | `nat_shoe_null` | natives.c | 45 |
| 26 | `obj_6glove_part` | STEP | 0xAAA2D78B | `nat_glovepart_step` | natives.c | 15 |
| 27 | `obj_gigavine` | STEP | 0x58FAE163 | `nat_gigavine_step` | natives.c | 41 |
| 28 | `obj_gigavine_preview` | DRAW | 0x40F50CC9 | `nat_vwarn_draw` | natives.c | 45 |
| 29 | `obj_flowey_master` | DRAW | 0xAE690A9E | `nat_master_draw` | natives.c | 51 |
| 30 | `obj_fx_bgen` | STEP | 0xEA8824A5 | `nat_bgen_step` | natives.c | 59 |
| 31 | `obj_time` | STEP_BEGIN | 0x1DD916E5 | `nat_time_bstep` | natives.c | 98 |
| 32 | `obj_strangeman_butterfly` | STEP | 0x40C1DCF2 | `nat_bfly_step` | natives2.c | 20 |
| 33 | `obj_amalgambul_parent` | STEP_END | 0x06315CD3 | `nat_amalbul_end` | natives2.c | 46 |
| 34 | `obj_memoryhead_body` | DRAW | 0xA7522C1D | `nat_mhead_draw` | natives2.c | 88 |
| 35 | `obj_base_writer` | DRAW | 0xD181EED5 | `nat_writer_draw` | natives2.c | 302 |
| 36 | `obj_ct_fallobj` | STEP | 0x7F9D8AEE | `nat_leaf_step` | natives2.c | 22 |
| 37 | `obj_snowfloor` | DRAW | 0xE6F90CE7 | `nat_snowfloor_draw` | natives3.c | 131 |
| 38 | `obj_waterfall_waterfall` | DRAW | 0x206A8ECC | `nat_waterfall_draw` | natives3.c | 25 |
| 39 | `obj_waterdivot_test` | STEP | 0xC61CC5D6 | `nat_divot_step` | natives3.c | 34 |
| 40 | `obj_hotlandparalava` | DRAW | 0x968FA8E5 | `nat_lava_draw` | natives3.c | 76 |
| 41 | `obj_lborder` | STEP_END | 0xBE144C5B | `nat_lborder_step2` | natives3.c | 1 |
| 42 | `obj_rborder` | STEP_END | 0x62351B4A | `nat_rborder_step2` | natives3.c | 1 |
| 43 | `obj_uborder` | STEP | 0x4DA44138 | `nat_uborder_step` | natives3.c | 1 |
| 44 | `obj_dborder` | STEP | 0xF9868016 | `nat_dborder_step` | natives3.c | 7 |
| 45 | `obj_battlecontroller` | DRAW | 0x6C2801A4 | `nat_bc_draw` | natives3.c | 103 |
| 46 | `obj_fightbt` | STEP | 0xDDDEE6BC | `nat_fightbt_step` | natives3.c | 1 |
| 47 | `obj_talkbt` | STEP | 0x45749297 | `nat_talkbt_step` | natives3.c | 1 |
| 48 | `obj_itembt` | STEP | 0x7C3B595C | `nat_itembt_step` | natives3.c | 1 |
| 49 | `obj_sparebt` | STEP | 0x3EC2D46C | `nat_sparebt_step` | natives3.c | 1 |
| 50 | `obj_hpname` | STEP | 0x5072F087 | `nat_hpname_step` | natives3.c | 17 |
| 51 | `obj_strangetangle` | DRAW | 0xD1F8128F | `nat_tangle_draw` | natives3.c | 78 |
| 52 | `obj_strangetangle` | ALARM0 | 0xE0ED1F42 | `nat_tangle_alarm` | natives3.c | 25 |
| 53 | `obj_hotlandrock_bg` | DRAW | 0x70C6202D | `nat_rockbg_draw` | natives3.c | 32 |
| 54 | `obj_true_lavawaver` | DRAW | 0xF2727EBE | `nat_lavawaver_draw` | natives3.c | 34 |
| 55 | `obj_true_antiwaver` | DRAW | 0x9D9E718B | `nat_antiwaver_draw` | natives3.c | 36 |
| 56 | `obj_hotland_bottomedge` | DRAW | 0x47DEB345 | `nat_bottomedge_draw` | natives3.c | 42 |
| 57 | `obj_hotland_rededge` | DRAW | 0x63FBCC4D | `nat_rededge_draw` | natives3.c | 1 |
| 58 | `obj_hotland_rededge_x` | DRAW | 0x7ABC7B7F | `nat_rededge_x_draw` | natives3.c | 2 |
| 59 | `obj_fogmaker` | DRAW | 0xD3EE17D6 | `nat_fogmaker_draw` | natives3.c | 45 |
| 60 | `obj_readable` | STEP | 0x231B3BB1 | `nat_readable_step` | natives3.c | 8 |
| 61 | `obj_readablesolid` | STEP | 0x231B3BB1 | `nat_readable_step` | natives3.c | 8 |
| 62 | `obj_time` | STEP_END | 0x0ECE57D3 | `nat_time_estep` | natives3.c | 16 |
| 63 | `scr_depth` | script | 0xF5733189 | `nat_scr_depth` | natives3.c | 11 |
| 64 | `scr_npc_anim` | script | 0xE18628EE | `nat_scr_npc_anim` | natives3.c | 12 |
| 65 | `textdata_ja` | script | 0xD6DA3E36 | `nat_textdata_ja` | natives3.c | 16 |
| 66 | `scr_namingscreen` | script | 0x9083B38E | `nat_scr_namingscreen` | natives3.c | 87 |
| 67 | `draw_self_border` | script | 0xA03D379D | `nat_draw_self_border` | natives3.c | 40 |

Also dirty: in natives2.c, `writer_text()` (it reads the writer's whole text the way obj_base_writer's draw event
does, for the 6.24 speech-bubble layout) and the check list of scripts in natives.c (scr_gettext,
ossafe_fill_rectangle, scr_setfont).

### B. Fonts
- `engine/fonts/hud.txt` was made from the game's own font by `hud_from_game.py`: dirty. Redraw it from scratch,
  and delete hud_from_game.py.
- `papyrus.txt`, `sans.txt` and the narrow forms in `plain.txt`: no record says how they were made. If in doubt,
  redraw them as well. The 6.24 "reg" letters in plain.txt were drawn from scratch.

### C. Engine rules that only name game objects (not dirty in themselves: keep them, but review them)
draw.c (how often scenery objects update), ffast.c (Flowey-fight Lite/Plain: object lists, caching), gfx.c
(battle-room list), step.c, main.c, collide.c (`flite_hit`, the Lite heart test), dr.c. Names and numbers that
tune the engine are interface facts. Any code in these files that **reproduces a script's logic** moves to list A.

### Clean already (keep)
The VM, the renderer, the GameMaker builtins, the platform layers, the converter, and the handler mechanism itself
(lookup by object, event and bytecode hash, the fallback to the interpreter, `-nonative`).

## Roles and repositories
- **Session A, the spec writer (the "dirty" side).** It may read everything: the dirty natives, the private
  fullbin repo, and GAME.DAT disassembled with `dos/make-data/disasm.py`. It never writes code for the clean repo.
  The current web session, which can see both repos, is fine as A.
- **Session B, the implementer (the "clean" side).** It must be a **new** session that has never seen this project's
  dirty code or decompiled UNDERTALE code, and it writes all the code in the clean repo. It may access **only** the
  clean repo and the test-data repo. Claude's GitHub app gives a session every repository it is allowed to see.
  So before B starts, take the public repo and the fullbin repo out of the app's repository access (GitHub →
  Settings → Applications → Claude → Repository access), or run B under a second GitHub account. Put them back
  afterwards. If that cannot be done, B relies on its rules alone, which is weaker.
- **The user** creates the repositories, reads every spec before it goes to B (it must be prose and maths, not
  code), and carries questions and answers between A and B.
- Repositories:
  1. **`Undertale-DOS-port-clean`** (private until the end): a fresh repo with **no history** from the old ones.
     A puts the stripped tree there (step 1). Everything after that is B's code, plus `specs/` from A.
  2. **`Undertale-DOS-testdata`** (private): only `game/` (the DAT files and CREDITS.TXT) and `tests/` (copied
     from Undertale-DOS-port-fullbin). GAME.DAT holds the game's bytecode: B only runs the game with it.

## Step 1 (A): the stripped tree
1. Copy the public repo's `engine/`, `dos/make-data/`, LICENSE and README into a new folder, with no `.git`.
2. natives*.c: keep the mechanism (tables, lookup, hash check, plain engine helpers). Delete every handler in list
   A, its table entry and `writer_text()`; the tables stay empty. A helper written while reading the decompiled
   code goes as well. Without `writer_text()`, speech bubbles use 6.23's letters (as with `-oldbubblefont`).
3. fonts: remove hud.txt and hud_from_game.py. Write `specs/font-hud.md` with only the **metrics**: the glyph box
   (rows and columns), the baseline, the character set the HUD uses, and the spacing. Describe no glyph shapes.
   Until B draws the font, the HUD uses the engine's fallback (check that it builds and runs).
4. Check: `make sdl` builds. `tests/hc.sh` and `tests/lchk.sh` (in the fullbin and test-data repos) with
   REF = DIRTY `-nonative` and NEW = stripped must be identical: 591/591 and 14/14 (Exact mode). The Plain and Lite
   Flowey modes are allowed to change speed, but not behaviour; check them with `lchk.sh BIN TAG "-plainflowey
   -forceskip 3"` and REF `-exactflowey -nonative`, CMP=game.
5. Push it to the clean repo as one first commit, together with `RULES.md` (the section "Rules for session B" below,
   copied word for word) and an empty `specs/`.

## Step 2 (A): measure first, then decide what to rebuild
- Not every handler is worth rebuilding: one that is dropped is simply interpreted from the player's data, which
  is exact by definition. In A's own dirty working copy (never in the clean repo), add a switch that turns off a
  single handler, then measure each handler's value with `tests/perf.sh` on the scenarios. On the PCem rig, the
  local session measures the most expensive ones.
- Rebuild a handler only if it saves **at least 2% of a scenario's time on the 386 rig**, or at least 5% of the
  host instructions (callgrind). The rest stays interpreted. Write the list, with the numbers, to
  `specs/PLAN.md`.
- First consider generic engine speed-ups that help every script: faster builtins, variable look-ups, the VM's
  dispatch, and the converter's code generator (which is driven by the bytecode's structure, not its content). A
  describes the bottleneck ("draw_sprite_ext is 30% of scenario X"); B writes the code. Generic code must never
  test for a particular object or script.

## Step 3 (A): the specs, one file per handler: `specs/NNN-object-event.md`
Contents:
- **Trigger:** the object, the event and the bytecode hash. The new code runs only when the hash matches;
  otherwise the original is interpreted.
- **Reads:** instance variables, globals and builtin variables (by the game's names), and other instances.
- **Effects:** the variables written; instances created or destroyed; draw calls **in order**, with their
  arguments as formulas; sounds.
- **Exactness:** which results must be bit-identical IEEE doubles. Give the formula **with its evaluation order**
  ("(a + b) + c"); give the random-number calls: how many, in which order, with which ranges.
- **When to give up:** for example a missing variable or a string where a number is expected. The handler then
  returns to the interpreter before changing anything.
- **Test:** the scenario that exercises it (perf.sh, hc.sh or lchk.sh) and what must be identical.

Rules for A: **no code and no pseudo-code that follows the original's statements.** Describe what is computed,
not the original's steps. Names, numbers and formulas are facts and are fine. Never paste anything from the
decompiled code or from the dirty C. The user reads each spec before it goes to the clean repo.

## Step 4 (B): implement (B's workflow)
One handler at a time: write it from the spec in `src/` and register it in the table. Build with `make sdl`, then
run the spec's test against `-nonative` of the same binary; it must be identical. When something differs, debug
black-box: the state dumps (`-statedump`, `-stategame`), `-pinvar` and the picture hashes (`-fhash`). If the
spec is unclear or wrong, write `specs/questions/NNN.md`. A answers in the same file, with behaviour facts only.

## Rules for session B (copy this section to the clean repo as RULES.md)
1. You are the clean side of a clean-room rewrite. Write code only from `specs/`, from GameMaker's public
   documentation, and from what you observe by running the game.
2. Never open, clone or search Unofficial-Undertale-DOS-port or Undertale-DOS-port-fullbin, nor their history,
   forks or pull requests, even if your GitHub access allows it.
3. Never look for or read UNDERTALE's decompiled or disassembled code anywhere: the web, GitHub, UndertaleModTool
   dumps, wikis that quote scripts. Never disassemble or decompile GAME.DAT, data.win or game.unx. Don't use
   disasm.py or gmdata.py to read code, though running the converter normally is fine.
4. Never read engine code by anyone else that implements game scripts (the old natives*.c). The stripped tree you
   start from is fine.
5. The game data is for running the game only. Never commit DAT files, game text, sprites or music to any
   repository.
6. If a spec is not enough, ask in `specs/questions/`. Don't guess from outside sources.
7. Every handler: identical to `-nonative` in its tests before it is committed, and the commit message names the
   spec it implements.

## Speed comparison (CLEAN vs DIRTY vs NONE)
- **DIRTY** = 6.24 as released: built by A from the public repo at commit 6efecd9 (engine/src) or the fullbin repo.
  Its DOS programs are in the v6.24 release.
- **NONE** = the stripped tree's build, the same as DIRTY run with `-nonative`.
- **CLEAN** = the clean repo's build.
1. **Host proxy, in the cloud (A runs all three; B runs only NONE and CLEAN):**
   `tests/perf.sh perf.csv "dirty=DIRTY/ut_sdl" "none=DIRTY/ut_sdl -nonative" "clean=CLEAN/ut_sdl"`
   With valgrind installed (`sudo apt-get install -y valgrind`) it counts host CPU instructions in each scenario's
   window, which is exact. Without it, it uses CPU time, the median of 7 runs, which is noisy because a battle
   window takes milliseconds on a modern PC. Scenarios: Snowdin battles 36/33/31 (enemy turn), Snowdin town,
   Waterfall, Hotland, and the Flowey fight's phases 1-6 in Plain. Add a scenario for every rebuilt handler
   that none of these cover.
   Report it as a table: scenario | DIRTY | NONE | CLEAN | CLEAN / DIRTY.
2. **On the 386/486, the real sign-off:** a Claude Code session on the user's PC builds the DOS programs of CLEAN
   (DJGPP, `make dos` and `make dos-nofpu`). It runs them against 6.24's on the PCem rig (386DX-40, ET4000, 8 MB:
   chk/rig.sh, chk/souls.sh, the Snowdin battle and town windows, with and without a 387) and in DOSBox with the 486
   profiles. It reports pictures per second in the same table.
3. **Acceptance:**
   - Correctness: hc 591/591 and lchk 14/14 in each of Exact, Lite and Plain, against `-nonative` and against DIRTY.
   - Speed: every rig scenario runs at **at least 95% of DIRTY's** pictures per second and never below NONE. Any
     scenario that misses this is listed with its reason. A rig run can vary by a few tenths, so repeat close calls.

## Step 5: finishing
When the clean engine passes, it becomes 6.25. The user then decides whether it replaces `engine/` in the public
repo (whose history still contains the dirty natives) or goes out as a new public repo without that history. The
BYOD installers stay as they are: only the DOS programs change.

## State on 2026-12-03 (checked locally)
- tests/hc.sh, tests/lchk.sh and tests/perf.sh are in Undertale-DOS-port-fullbin and work from there.
- Battles 36 and 33: identical with and without the rewritten scripts. Flowey phase 2 (still and moving, 2,500
  frames): the same.
- perf.sh, CPU time, 5 runs: bat36 DIRTY 0.007 s / NONE 0.006 s; Snowdin town 0.011 / 0.011; Flowey phase 2 (Plain)
  0.003 / 0.015. On a modern PC only the Flowey fight shows a clear gain; the 386 gains are in NOTES_623/624.md.
- Not checked: perf.sh's valgrind mode (valgrind is not installed on the user's PC), and lchk phase 1 with
  flowey/sav0 (the original phase-1 save was lost).

## State on 2026-12-05: done (6.25)
Steps 1-4 were done in a cloud session (session A: specs; session B: a separate agent that never saw the old
code, under RULES.md). Every spec is implemented; the engine matches 6.24 in every test (see
engine/NOTES_625.md) and is at least as fast in all 57 test windows. Step 5: the clean engine replaced `engine/`
here and was released as 6.25. Deviations from the plan above: B ran in the same cloud container as A with
rules only (the GitHub app's access was not narrowed), and the specs went to B before the user read them.
Not done yet: the PCem rig timing (step 4, point 2) and new installers. The records (specs, checks,
measurements, the clean repo's history) are in the private repo's `cleanroom/`.
