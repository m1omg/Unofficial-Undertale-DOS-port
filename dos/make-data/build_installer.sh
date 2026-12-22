#!/usr/bin/env bash
set -euo pipefail

if (( $# < 1 || $# > 2 )); then
    echo "Usage: $0 {linux|windows} [release-folder]" >&2
    exit 2
fi

platform=$1
src=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
base=$(dirname -- "$src")
project=$(dirname -- "$base")
release=${2:-"$src/UNDERTALE-DOS-BYOD-GUI"}
mkdir -p -- "$release"
release=$(cd -- "$release" && pwd -P)
scratch=$(mktemp -d "$src/.installer-build.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
export TMPDIR="$scratch" PYINSTALLER_CONFIG_DIR="$scratch/cache" PYTHONDONTWRITEBYTECODE=1

linux_ff="$project/deps/ffmpeg-7.0.2-amd64-static"
win_ff="$project/deps/ffmpeg-7.1.1-essentials_build"
export WINEPREFIX="$project/wine" WINEDEBUG=-all

# Build against clean inputs so the archive contains only the listed DOS files.
mkdir -- "$scratch/payload"
for name in UNDERTAL.EXE UTNOFPU.EXE UT4FPU.EXE UT4NOFPU.EXE SAVECONV.EXE PLAY.BAT PLAY4.BAT SETUP.BAT README.TXT HOW-TO-PLAY.TXT; do
    cp -- "$base/$name" "$scratch/payload/"
done

winpath() {
    local path=$1
    printf 'Z:%s' "${path//\//\\}"
}

args=(--noconfirm --onefile --noupx --log-level WARN
      --hidden-import zlib_ng.zlib_ng)
case "$platform" in
    linux)
        name=UNDERTALE-DOS-Installer-Linux
        cmd=("$project/venv-linux-624/bin/python" -m PyInstaller)
        args+=(--name "$name" --distpath "$scratch/dist" --workpath "$scratch/work"
               --specpath "$scratch" --add-data "$scratch/payload:dos-files"
               --add-binary "$linux_ff/ffmpeg:ffmpeg"
               --add-binary "$linux_ff/ffprobe:ffmpeg"
               "$src/ut_dos_installer.py")
        ;;
    windows)
        name=UNDERTALE-DOS-Installer-Windows
        cmd=(wine 'C:\py312\python.exe' -m PyInstaller)
        export PYINSTALLER_CONFIG_DIR="$(winpath "$scratch/cache")"
        export TEMP="$(winpath "$scratch")" TMP="$(winpath "$scratch")"
        args+=(--windowed --name "$name" --distpath "$(winpath "$scratch/dist")"
               --workpath "$(winpath "$scratch/work")" --specpath "$(winpath "$scratch")"
               --add-data "$(winpath "$scratch/payload"):dos-files"
               --add-binary "$(winpath "$win_ff/bin/ffmpeg.exe"):ffmpeg"
               "$(winpath "$src/ut_dos_installer.py")")
        name+=.exe
        ;;
    *)
        echo "Unknown platform: $platform" >&2
        exit 2
        ;;
esac
(
    cd -- "$scratch"
    ulimit -c 0
    timeout --kill-after=15s 900s nice -n 10 "${cmd[@]}" "${args[@]}"
)

# Preserve the old converter byte-for-byte and ship notices for both builds.
mkdir -p -- "$release/make-data" "$release/licenses/"{linux,windows}/{numpy,pillow,zlib-ng,ffmpeg}
cp -- "$scratch/payload/"* "$release/"
cp -- "$src/THIRD-PARTY.TXT" "$release/"
for script in build_dos codegen disasm export_game export_gfx export_snd gmdata make_dos_data mus11 opcodes; do
    cp -- "$src/$script.py" "$release/make-data/"
done
cp -- "$src/TEXT-MODE.TXT" "$release/make-data/"

linux_lib="$project/venv-linux-624/lib/python3.12/site-packages"
win_python="$WINEPREFIX/drive_c/py312"
win_lib="$win_python/Lib/site-packages"
linux_licenses="$release/licenses/linux"
win_licenses="$release/licenses/windows"
pbs="$project/pbs-python/cpython-3.12.16-linux-x86_64-gnu"
cp -- "$pbs/lib/python3.12/LICENSE.txt" "$linux_licenses/Python.txt"
cp -- "$win_python/LICENSE.txt" "$win_licenses/Python.txt"
cp -- "$project/UNDERTALE-DOS-BYOD/make-data/UNDERTALE-DOS-BYOD-GUI/licenses/linux/Tcl.txt" "$linux_licenses/Tcl.txt"
cp -- "$project/UNDERTALE-DOS-BYOD/make-data/UNDERTALE-DOS-BYOD-GUI/licenses/linux/Tk.txt" "$linux_licenses/Tk.txt"
cp -- "$win_python/tcl/tk8.6/license.terms" "$win_licenses/Tcl-Tk.txt"
cp -- "$linux_lib/pyinstaller-6.22.3.dist-info/licenses/COPYING.txt" "$release/licenses/PyInstaller.txt"
cp -R -- "$linux_lib/numpy-2.5.5.dist-info/licenses/." "$linux_licenses/numpy/"
cp -- "$win_lib/numpy-1.26.4.dist-info/LICENSE.txt" "$win_licenses/numpy/"
for pkg in pillow zlib-ng; do
    case "$pkg" in
        pillow) info=pillow-13.0.0.dist-info ;;
        zlib-ng) info=zlib_ng-1.1.0.dist-info ;;
    esac
    cp -R -- "$linux_lib/$info/licenses/." "$linux_licenses/$pkg/"
    cp -R -- "$win_lib/$info/licenses/." "$win_licenses/$pkg/"
done
cp -- "$linux_ff/GPLv3.txt" "$linux_ff/readme.txt" "$linux_licenses/ffmpeg/"
cp -- "$win_ff/LICENSE" "$win_ff/README.txt" "$win_licenses/ffmpeg/"
cp -- "$scratch/dist/$name" "$release/"
wc -c -- "$release/$name"
