# 386 and 486 optimization results

Release 6.47 includes both runtimes in the same folder. Measurements compare
the 6.47 programs with 6.46. Neither build changes the data files or save format.
The detailed [4 MB play samples](tests/PCEM4MB.CSV) and
[8 MB comparisons](tests/PCEM8MB.CSV) include the log windows and CPU settings.

## Choosing a build

- **8 MB or more** — use the standard build. Run `PLAY.BAT`, or start
  `UTNOFPU.EXE` directly on a machine without a 387.
- **4 MB** — use the compact build on a writable hard disk. Run `PLAY4.BAT`
  or `PLAY4 NOFPU`. For the most responsive setting on a plain 386, try
  `PLAY4 NOFPU -nosound`. The launcher selects 320×200 VGA, reduced scenery,
  faster text and the 386 Flowey setting. Use the regular launcher for other settings.

Put your five verified DAT files and
`CREDITS.TXT` beside the executables. Keep the existing installation and saves
until you have tested your copy. The compact build uses CWSDPMI disk paging.
Allow several megabytes for `CWSDPMI.SWP` in addition to the game files.
Slow disks can cause pauses, especially when entering rooms.

## Normal-speed play with 4 MB

PCem v17 emulated a 386DX-40 without a 387, 4 MB of RAM, an ISA ET4000 and
MS-DOS 6.00. Sound tests used a Sound Blaster 16 at 11025 Hz with silent host
output. The tests used the `PLAY4` settings, seed 7 and scripted inputs. They
kept normal pacing and frame skipping. FPS counts displayed pictures. Game
steps include updates where the engine only ran the game logic.
The Snowdin replay walks in all four directions and scrolls the camera.
The CSV also lists a separate stationary sample as “Snowdin standing”.

| Scene | Log frames, end excluded | Sound | FPS | Steps/s | Longest gap |
|---|---:|:---:|---:|---:|---:|
| Snowdin town | 560–900 | On | 11.5 | 23.8 | 1760 ms |
| Snowdin town | 560–900 | Off | 13.0 | 25.0 | 1532 ms |
| Toriel | 1010–1350 | On | 14.7 | 24.3 | 500 ms |
| Toriel | 1010–1350 | Off | 16.7 | 25.3 | 472 ms |
| Glyde | 1010–1350 | On | 6.4 | 15.8 | 574 ms |
| Glyde | 1010–1350 | Off | 7.3 | 20.2 | 494 ms |
| Asriel tunnel | 1680–1830 | Off | 5.2 | 19.0 | 206 ms |
| Flowey | 560–900 | On | 6.3 | 17.3 | 2485 ms |

Standing in Snowdin reached 27.3 FPS with sound. During the walk, the
longest pause coincided with three graphics reads at log frame 582.
Repeating the 340-step walk without the diagnostic log yielded
12.3 displayed FPS with sound and 13.7 muted, using the
engine's count of displayed frames divided by elapsed time.

These windows start after room entry. The first transfer into Snowdin took
about 4.6 seconds between pictures. Toriel and Glyde had entry gaps of about
3 seconds. A direct jump to Asriel took 7.7 seconds to load. Flowey fell
to 2.2 displayed FPS over frames 800–899 with sound.
The 4 MB build remains experimental. These samples do not establish that the
entire game runs smoothly or that a full playthrough fits without swapping.

On the 4 MB 386 with a 387, the same Snowdin walk with sound reached
12.2 FPS. On a 4 MB 486DX2-66 with sound, Snowdin reached 27.7 FPS,
Glyde 23.8 FPS and Flowey 19.9 FPS over the corresponding windows.
These are emulated results.

Separate DOSBox checks with 4 MB and sound saw the swap file grow to
3,564 KB. Both compact programs also completed startup and a stationary
Snowdin test with 3 MB in DOSBox. The 3 MB tests used up to 3,992 KB of disk swap
and did not measure playability on a period CPU.

### Repeating the walk

Copy `engine/tests/MOVE.TXT` and `engine/tests/MOVE.RSP` into a fresh copy
of the 6.47 installation. In DOS, run `UT4NOFPU @MOVE.RSP` on a plain 386
or `UT4FPU @MOVE.RSP` with a 387 or 486DX. The test enters town at step 510,
starts walking at 560 and exits at 900. For a silent run, replace
`-sound -rate 11025` in the response file with `-nosound`.

The diagnostic log uses a 128 KB buffer. Copy `FT.TXT` back to the host and run
the following from the repository root.

    python3 -B engine/tests/frame_times.py FT.TXT --start 560 --stop 900

## Standard build with 8 MB

PCem used the same ISA video card, with sound off. This comparison used
`-fast` to measure the cost of drawing every frame. Each value sums logic,
rendering and presentation over a 120-frame window. The baseline rebuilt
byte-for-byte from the original source.

| CPU and scene | Original ms/frame | Updated ms/frame | Reduction |
|---|---:|---:|---:|
| 386DX-40 + 387, Asriel tunnel | 289.21 | 211.87 | 27% |
| 386DX-40, no 387, Asriel tunnel | 287.40 | 209.82 | 27% |
| 386DX-40 + 387, Asriel final form | 157.71 | 113.72 | 28% |
| 386DX-40, no 387, Asriel final form | 165.18 | 113.06 | 32% |
| 386DX-40 + 387, Glyde | 166.33 | 144.31 | 13% |
| 386DX-40, no 387, Glyde | 164.54 | 142.28 | 14% |
| 486DX2-66, Asriel final form | 55.66 | 43.04 | 23% |

The tunnel used mode 13h at frames 1680–1799. The final form used VGA mode X
at 1650–1769 and Glyde used mode X at 1290–1409. Each run entered the
battle at frame 960 and started drawing 20 frames before the measured window.

## Implementation and checks

- The DOS stub now honors the 128 KB C stack, freeing 384 KB. The compact
  build limits graphics, sound and bytecode caches and locks interrupt code
  and data explicitly so CWSDPMI can page out other code.
- The renderer reuses scratch space for dithered sprites, resolves stacked
  wall layers in drawing order and converts only the necessary VGA spans. The
  accelerated Flowey renderer keeps the same transformed-image limit across
  memory configurations to avoid changes at sprite edges.
- The optional `-catchup` switch bounds the time spent on skipped steps and
  retains two ticks of lag after slow drawing. It leaves explicit `-skip`,
  even motion and the special Flowey pacing rules alone.
- Standard and compact SDL builds each matched the baseline in 645 scenarios
  in each of three configurations (default, reduced scenery and portable math).
  Tests compared frame and game-state hashes. Each DOS pair also matched
  20 battle windows and 48 video memory comparisons against the original.
  A separate Flowey test compared 400 frames with the original 16 MB run
  because the original 8 MB run changed some edge pixels when evicting copies.
  All four new programs matched the 16 MB reference.
  The no-FPU assembly and linked library checks found no x87 instructions.
  See [engine testing instructions](README.md#regression-checks).
