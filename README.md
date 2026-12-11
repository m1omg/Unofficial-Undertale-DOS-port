# Unofficial UNDERTALE DOS port - 6.46.1 (bring your own game data)

An unofficial MS-DOS runtime for UNDERTALE, made for 386/486-era PCs with VGA.
**All rights to UNDERTALE belong to Toby Fox.** This repository contains no game
data: you need your own copy of UNDERTALE (Steam/GOG). The installer converts
your copy into the DOS data files (GAME.DAT, GFX.DAT, SFX.DAT, MUSIC.DAT,
MUSIC11.DAT) and checks them against the verified hashes (the same data files since 6.22).

## Install

Download from the [Releases](../../releases) page:

* **Windows:** `UNDERTALE-DOS-Installer-Windows.exe`
* **Linux x86-64:** `UNDERTALE-DOS-Installer-Linux` (`chmod +x` first). Use 6.46.1 or newer: the Linux
  installers of 6.24 to 6.46 close at once ("Illegal instruction") on PCs without AVX-512. It needs an x86-64
  CPU with SSE4.2 (Intel Core i3/i5/i7 or newer, AMD FX or Ryzen) and glibc 2.27 or newer (Ubuntu 18.04,
  Debian 10, Linux Mint 19 or newer).

Pick your UNDERTALE folder and a destination, press Install, and wait until all
five files say IDENTICAL. Then run `PLAY.BAT` in DOSBox or copy the folder to a
DOS PC. Existing saves in the destination are kept.

Already have 6.24 to 6.45? Run the new installer on the same folder (it keeps saves and settings), or copy
UNDERTAL.EXE, UTNOFPU.EXE, SAVECONV.EXE and README.TXT from the package zip over yours: the data files are
the same. 6.46.1 changes only the Linux installer: its game and DOS programs are 6.46's.

To check a copy of the game (a CF card, floppies), use the installer's **Check a DOS folder...** button
(or `--check FOLDER`); on the DOS PC, SETUP's **Check the game files**.

Without the installers: `dos/make-data/make_dos_data.py` (Python 3.11+, NumPy,
Pillow, zlib-ng, FFmpeg 7.x) - see `dos/HOW-TO-PLAY.TXT`.

## Requirements (DOS)

386DX or better (UTNOFPU.EXE runs without a math coprocessor), 8 MB RAM
minimum, VGA, optional Sound Blaster. Full details, controls and the change log
are in `dos/README.TXT`.

Verified input: Linux Steam UNDERTALE 1.08. Windows `data.win` is accepted; if
the hashes differ the installer stops and says so.

## License

The MS-DOS engine is GPL-3.0 (see LICENSE). Bundled third-party software is
listed in `dos/THIRD-PARTY.TXT`.
