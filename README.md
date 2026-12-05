# Unofficial UNDERTALE DOS port - 6.25 (bring your own game data)

An unofficial MS-DOS runtime for UNDERTALE, made for 386/486-era PCs with VGA.
**All rights to UNDERTALE belong to Toby Fox.** This repository contains no game
data: you need your own copy of UNDERTALE (Steam/GOG). The installer converts
your copy into the DOS data files (GAME.DAT, GFX.DAT, SFX.DAT, MUSIC.DAT,
MUSIC11.DAT) and checks them against the verified hashes (6.25 uses the same data
files as 6.24).

## Install

Download from the [Releases](../../releases) page:

* **Windows:** `UNDERTALE-DOS-Installer-Windows.exe` (from the v6.24 release)
* **Linux x86-64:** `UNDERTALE-DOS-Installer-Linux` (from the v6.24 release, `chmod +x` first)
* **6.25 programs:** `UNDERTALE-DOS-6.25-BYOD-package.zip` (v6.25 release): after installing with a 6.24
  installer, copy its UNDERTAL.EXE, UTNOFPU.EXE, SAVECONV.EXE and README.TXT over the installed ones.

Pick your UNDERTALE folder and a destination, press Install, and wait until all
five files say IDENTICAL. Then run `PLAY.BAT` in DOSBox or copy the folder to a
DOS PC. Existing saves in the destination are kept.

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
