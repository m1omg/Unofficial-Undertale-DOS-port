# Updating the installers without rebuilding them

## Packaging 6.47

The Linux and Windows bundles retain the 6.46.1 runtimes. Both installers now
include `UT4FPU.EXE`, `UT4NOFPU.EXE` and `PLAY4.BAT`. Use a clean staging
directory containing only the ten files in `ut_dos_installer.DOS_FILES`.
From `dos/make-data`, prepare the payload and compile the installer entry
with the same Python minor version as the old bundles.

    mkdir payload
    python3 -B -c "import shutil, ut_dos_installer as u; [shutil.copy2(u.HERE.parent / n, 'payload') for n in u.DOS_FILES]"
    python3.12 -B -c "import marshal, pathlib; p = pathlib.Path('ut_dos_installer.py'); pathlib.Path('entry.bin').write_bytes(marshal.dumps(compile(p.read_bytes(), p.name, 'exec', dont_inherit=True, optimize=0)))"

Run the commands below from `installer-update/` with `../payload` and
`ut_dos_installer=../entry.bin`. The updated entry uses the same imports as
6.46.1. When updating a seven-file bundle, `repack.py` adds the three compact
files using the original platform's directory separators and entry types.
It only adds them when the new installer entry is also supplied.

Check all ten installed files against the payload. Run `cpucheck.sh` with
a verified DOS folder. On a host whose own glibc requires AVX or AVX-512,
set `QEMU_LD_PREFIX` to a baseline x86-64 Linux root containing its loader
and system libraries. The host's dynamic loader must run on the emulated CPU.

## Replacing existing entries

The installers (`UNDERTALE-DOS-Installer-Linux`, `-Windows.exe`) are PyInstaller one-file programs that carry
the DOS files (`dos-files/`: UNDERTAL.EXE, UTNOFPU.EXE, SAVECONV.EXE, PLAY.BAT, SETUP.BAT, README.TXT,
HOW-TO-PLAY.TXT) next to Python, NumPy, Pillow, zlib-ng and FFmpeg. While the data and the converter stay the
same, a new version only needs new DOS files: `repack.py` rewrites the bundle with them and keeps every other
entry's bytes, its order and the bundle's Python version. 6.25's installers were made this way from 6.24's
(and repacking 6.24's with its own files gives them back byte for byte).

    pip install pyinstaller==6.22.3          # only to read and check bundles
    # Linux: the bundle is the ELF section "pydata"
    objcopy --dump-section pydata=old.pkg UNDERTALE-DOS-Installer-Linux
    python3 repack.py old.pkg new.pkg NEW_DOS_FILES_DIR [ut_dos_installer=ENTRY.bin]
    objcopy --update-section pydata=new.pkg UNDERTALE-DOS-Installer-Linux NEW-Installer-Linux
    # Windows: the bundle is at the end of the .exe
    python3 repack.py UNDERTALE-DOS-Installer-Windows.exe NEW-Installer-Windows.exe NEW_DOS_FILES_DIR [...]

`patchentry.py` (run with Python 3.12, the installers' Python) changes text constants of the installer's
compiled main script (its version line) without recompiling it: `python3.12 patchentry.py OLD.bin NEW.bin`,
where OLD.bin is the bundle's `ut_dos_installer` entry (PyInstaller's CArchiveReader extracts it); edit the
`subs` table first. A change of the installer's code or of the converter needs a real rebuild
(`build_installer.sh`, see HANDOVER.md).

## The Linux installer's libraries (6.46.1)

PyInstaller copies some of the build PC's own system libraries into the Linux bundle. 6.24's build PC gave it a
libz.so.1 compiled for AVX-512 and a libstdc++.so.6 / libgcc_s.so.1 compiled for AVX2 that need glibc 2.38, so
the Linux installers of 6.24 to 6.46 closed at once on most PCs. `repack_libs.py` rewrites a bundle with entries
dropped (`-NAME`) or replaced (`NAME=FILE`), every other entry's bytes kept:

    objcopy --dump-section pydata=old.pkg UNDERTALE-DOS-Installer-Linux
    python3 repack_libs.py old.pkg new.pkg -libstdc++.so.6 -libgcc_s.so.1 libz.so.1=/usr/lib/x86_64-linux-gnu/libz.so.1.3
    objcopy --update-section pydata=new.pkg UNDERTALE-DOS-Installer-Linux NEW-Installer-Linux

(6.46.1: the libz.so.1 of Ubuntu 24.04's zlib1g, a plain x86-64 build; the C++ runtime comes from the system.)

## Checking an installer on other CPUs

`cpucheck.sh INSTALLER [DOS_FOLDER]` runs the Linux installer under QEMU's emulated AMD Zen 2 (AVX2, no AVX-512)
and Intel Nehalem (SSE4.2, no AVX): it must start on both, and `--check DOS_FOLDER` must pass on both (needs
qemu-user). Run it before every release. `unpack.py` unpacks a bundle the way the bootloader does (no
PyInstaller needed).

`selftest.py` checks the converter's CPU-dependent steps against a DOS folder's GAME.DAT and GFX.DAT (the
palette's colour map, the zlib-ng bytes of every graphic) and prints hashes of the Oklab maths and of a
synthetic palette, to compare CPUs. It runs inside a test copy of the installer, in place of its main script:

    python3.12 -c "import marshal; c = compile(open('selftest.py', 'rb').read(), 'ut_dos_installer.py', 'exec', dont_inherit=True, optimize=0); open('st.bin', 'wb').write(marshal.dumps(c))"
    python3 repack_libs.py new.pkg test.pkg ut_dos_installer=st.bin
    objcopy --update-section pydata=test.pkg NEW-Installer-Linux TEST-Installer-Linux
    ./TEST-Installer-Linux DOS_FOLDER                    # on this CPU
    ./cpucheck.sh --run TEST-Installer-Linux DOS_FOLDER  # on the emulated ones
