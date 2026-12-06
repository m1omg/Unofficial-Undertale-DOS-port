# Updating the installers without rebuilding them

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
