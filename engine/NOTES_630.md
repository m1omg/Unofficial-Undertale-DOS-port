# UNDERTALE DOS 6.30 - work notes (2026-12-08, Claude)

6.30 is 6.29 plus the clean-room session B's a7161cb (gfx.c) and 0823e3f (natives.c: specs 072-076, written by
session A from the events' byte code), and session A's 7687bd3 (bi_file.c, audio.c). The game is the same.

## A new yardstick: the DOS programs in DOSBox at a fixed speed
`tests/dosmeas.sh` (testdata) runs UNDERTAL.EXE or UTNOFPU.EXE in DOSBox with core=normal, cycles=fixed 10000 (about
10 M instructions a second, near a 386DX-40), the arguments through a DJGPP response file (@A.TXT: the 126-character
DOS command line is too short for the test switches). The program's own instruction mix (x87, soft float, the JIT
rows) is what is counted; the ISA card's and the disk's slowness are not. Windows: `tests/dos-battles.txt` (dust24
the monster dust, asg100 Asgore's fire, tor22 Toriel's fire, nap20t Napstablook's tears, nap20b his speech bubbles);
6.29's numbers: `tests/dos-base629/`. -ftlog FILE gives each frame's phases and disk reads.

## Battles (B)
- gfx.c: blend tables made only when a blend reads them (with the 386 quality the blits dither and never do:
  Asgore's 90 embers, each its own alpha, had two 256-entry tables built for each one every frame); turned blits
  walked only over each row's span (the spear tested ~6 of 7 pixels of its box for nothing); the 32-bit turned walk
  also for big sprites (up to +-2046 source pixels; checked against the double code: 0 mismatches in 30.6 M pixels
  of Asgore's battle); the soul sprites found by size before name (the first battle frame compared ~1100 names with
  27: battle entry 724 -> 448 ms in the harness).
- natives.c: spec 072 (the writer's waving letters, the speech bubbles' `shake` 39-43, also the still-text case),
  073 (blt_minihelix Step, Toriel), 074 (blt_crybullet / blt_crybullet2 Step, Napstablook), 075
  (obj_sinefire_asghelix Step, its heart test as spec 033's), 076 (obj_orangeparticle Step).
- Harness, 6.29 -> 6.30 (step + draw + present a frame): asg100 349 -> 160 ms (387), 560 -> 363 ms (no FPU); nap20b
  35 -> 24 / 52 -> 38; tor22 36 -> 34 / 62 -> 61; dust24 and nap20t unchanged (next).

## Disk (A)
- Saves rewrite FILE0, FILE9 and UNDERTALE.INI in place (bi_file.c gm_fopen_rewrite / gm_fclose_rewrite: "r+b",
  written from the start, ftruncate when shorter): DOS no longer frees and allocates their clusters - two FAT updates
  (both copies) and a directory write fewer per file, head moves on an early IDE disk without a cache. The files are
  byte-identical (Linux and the DOS program in DOSBox, also over a longer old file).
- Save-folder files read once and kept (bi_file.c gm_read_all, 8 entries up to 64 KB, a missing file too), dropped
  when the game writes, deletes or renames one: the title read UNDERTALE.INI 64 times at the start (73 opens of
  save-folder files in a short run became 9). DOS runs one program, so nothing else changes them.
- Music read-ahead 16 blocks (16 KB, ~3 s at 11 kHz) instead of 8: half as many reads, each mostly head move and DOS
  call (the rig: up to ~90 ms when other files were read in between); 8 when memory is short. The same bytes.

## Checks (against 6.29's engine a7d73ce)
Session A: fchk 14/14 in Exact, default, -forceskip 3, Lite / Plain / 386 -forceskip 3, Lite with the 386 options,
the portable build; hc 592 identical in the default game, with the 386 options and -stilltext 2; Toriel (2200
frames), Napstablook (2500, also -stilltext 1 and -lite), the dust (1400), Asgore (groups 100 and 101, 2600) played
long, state and picture every frame, identical. Session B: the same and hc against -nonative, DOSBox frame dumps
of asg100 and tor22 from both programs equal to the Linux build's. No x87 in the no-FPU program's assembly.
