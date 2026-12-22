#!/usr/bin/env bash
set -euo pipefail

if (( $# < 1 || $# > 3 )); then
    echo "Usage: $0 {linux|windows} [release-folder] [game-assets]" >&2
    exit 2
fi

src=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
project=$(cd -- "$src/../.." && pwd -P)
release=$(cd -- "${2:-"$src/UNDERTALE-DOS-BYOD-GUI"}" && pwd -P)
assets=$(cd -- "${3:-/mnt/f7241a0a-ad3e-4844-a76b-9273f993ced5/UNDERTALE-DOS/Undertale/assets}" && pwd -P)
reference="${assets%/*}/dos_port_fast_milestone_2026-11-15/out_fast"
scratch=$(mktemp -d "$src/.installer-test.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
export TMPDIR="$scratch" PYTHONDONTWRITEBYTECODE=1
unset DISPLAY WAYLAND_DISPLAY

winpath() {
    local path=$1
    printf 'Z:%s' "${path//\//\\}"
}

dest="$scratch/DOS game"
case "$1" in
    linux)
        # Only the bundle can supply FFmpeg with this empty PATH.
        command=("$release/UNDERTALE-DOS-Installer-Linux" --cli --game "$assets" --dest "$dest")
        prefix=(env PATH="$scratch")
        ;;
    windows)
        export WINEPREFIX="$project/wine" WINEDEBUG=-all
        export TEMP="$(winpath "$scratch")" TMP="$(winpath "$scratch")"
        command=(wine "$(winpath "$release/UNDERTALE-DOS-Installer-Windows.exe")"
                 --cli --game "$(winpath "$assets")" --dest "$(winpath "$dest")")
        prefix=()
        ;;
    *) echo "Expected linux or windows." >&2; exit 2 ;;
esac
ulimit -c 0

run() {
    timeout --kill-after=15s 600s nice -n 10 "${prefix[@]}" "${command[@]}" "$@"
}

check_install() {
    local log=$1 name
    tr -d '\r' < "$log" | grep -E 'FFmpeg: .*_MEI.*[/\\]ffmpeg[/\\]ffmpeg(\.exe)?$'
    grep "ffmpeg version ${expected_version}" "$log"
    test "$(grep -c ' IDENTICAL' "$log")" -eq 5
    test ! -e "$dest/.ut-dos-install-work"
    for name in UNDERTAL.EXE UTNOFPU.EXE UT4FPU.EXE UT4NOFPU.EXE SAVECONV.EXE PLAY.BAT PLAY4.BAT SETUP.BAT README.TXT HOW-TO-PLAY.TXT; do
        cmp -- "$release/$name" "$dest/$name"
    done
    cmp -- "$assets/credits.txt" "$dest/CREDITS.TXT"
    (
        cd -- "$dest"
        sha256sum -c <<'SUMS'
9bb9a536dc50ac8e7ba855074e33ef01711ea16304ed6c9fc4a5837548503f10  GAME.DAT
5d7ec580672681e948b289bcbee3ecea55a7293330989d17f3d237208de9e7d8  GFX.DAT
76edaf2c26b0bc2c98b42db3fc56b8cb8b0119a6cefb328b1429454b7fbd73d9  MUSIC.DAT
560101b3695584f04da2d8837357f1bd7e414afdb0196dab43c1a3b1c234779b  MUSIC11.DAT
5ab91c4406261cbca344a3e1d2117ac7f9df38babc33a991f83f04b39bb1c9e2  SFX.DAT
SUMS
    )
    if [[ -d "$reference" ]]; then
        for name in GAME.DAT GFX.DAT MUSIC.DAT MUSIC11.DAT SFX.DAT; do
            cmp -- "$reference/$name" "$dest/$name"
        done
        echo "All five DAT files also matched the installed reference byte-for-byte."
    fi
}

case "$1" in
    linux) expected_version=7.0.2 ;;
    windows) expected_version=7.1.1 ;;
esac

printf '\nFresh destination\n'
time run < /dev/null | tee "$scratch/fresh.log"
check_install "$scratch/fresh.log"

printf '\nOverwrite refusal and preservation\n'
saves=(FILE{0..9} UNDE~E65.INI SYST~1 SYST~2.INI CONFIG.INI OPTIONS.INI UNDERTAL.CFG LAST.CFG personal.txt)
for name in "${saves[@]}"; do
    printf 'Fixture %s\n' "$name" > "$dest/$name"
done
(cd -- "$dest" && sha256sum -- "${saves[@]}") > "$scratch/saves.sha256"
printf 'Unapproved replacement fixture\n' > "$dest/play.bat.test-fixture"
mv -- "$dest/play.bat.test-fixture" "$dest/PLAY.BAT"
(cd -- "$dest" && sha256sum PLAY.BAT) > "$scratch/before.sha256"
status=0
run < /dev/null > "$scratch/refused.log" 2>&1 || status=$?
cat "$scratch/refused.log"
test "$status" -eq 130
(cd -- "$dest" && sha256sum -c "$scratch/before.sha256" "$scratch/saves.sha256")

printf '\nApproved replacement in existing destination\n'
time run --replace < /dev/null | tee "$scratch/approved.log"
check_install "$scratch/approved.log"
(cd -- "$dest" && sha256sum -c "$scratch/saves.sha256")

printf '\nBundled CLI tests passed.\n'
