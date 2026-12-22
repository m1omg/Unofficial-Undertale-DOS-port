# Unofficial UNDERTALE DOS port 6.47

An unofficial MS-DOS runtime for UNDERTALE, made for 386/486-era PCs with VGA.
**All rights to UNDERTALE belong to Toby Fox.** This repository contains no game
data: you need your own copy of UNDERTALE (Steam/GOG). The installer converts
your copy into the DOS data files (GAME.DAT, GFX.DAT, SFX.DAT, MUSIC.DAT,
MUSIC11.DAT) and checks them against the verified hashes (the same data files since 6.22).

## Install

Download an installer or the manual package from [release 6.47](https://github.com/m1omg/Unofficial-Undertale-DOS-port/releases/tag/v6.47).

* **Windows x86-64** — `UNDERTALE-DOS-Installer-Windows.exe`
* **Linux x86-64** — `UNDERTALE-DOS-Installer-Linux`. Run `chmod +x UNDERTALE-DOS-Installer-Linux` first.
  Requires SSE4.2 and glibc 2.27 or newer. This build retains the 6.46.1 fix for PCs without AVX-512.
* **Manual install** — `UNDERTALE-DOS-6.47-BYOD-package.zip` includes the DOS programs and the
  Python converter. See [HOW-TO-PLAY.TXT](dos/HOW-TO-PLAY.TXT) for dependencies and commands.

Pick your UNDERTALE folder and a destination, press Install, and wait until all
five files say IDENTICAL. Then run `PLAY.BAT` in DOSBox or copy the folder to a
DOS PC. Existing saves in the destination are kept.

Already have verified data from 6.24 or newer? Back up your saves, then copy
the EXE, BAT and TXT files from the package into the installed folder.
The data and save formats are unchanged.

To check a copy of the game (a CF card, floppies), use the installer's **Check a DOS folder...** button
(or `--check FOLDER`); on the DOS PC, SETUP's **Check the game files**.

## Playing in DOS

Use a 386DX or better with VGA and an optional Sound Blaster. Both builds
share the same data and saves. The installers include both.

| RAM | With a 387, 486DX or later | Without a math coprocessor |
|---|---|---|
| 8 MB or more | `PLAY 387` | `PLAY NOFPU` |
| 4 MB, experimental | `PLAY4` | `PLAY4 NOFPU` |

On a plain 386, try `PLAY4 NOFPU -nosound` for extra speed. Leave several MB
free on a writable drive for disk paging. Room loads can pause for seconds.
Some demanding fights still run at around 6 FPS on an emulated 386DX-40.

In nine 8 MB PCem samples, frame times fell by 13–32% compared with 6.46.
See the [timings and limitations](engine/NOTES_386.md), [DOS manual](dos/README.TXT)
and [build instructions](engine/README.md).

Verified input: Linux Steam UNDERTALE 1.08. Windows `data.win` is accepted; if
the hashes differ the installer stops and says so.

## License

The MS-DOS engine is GPL-3.0 (see LICENSE). Bundled third-party software is
listed in `dos/THIRD-PARTY.TXT`.
