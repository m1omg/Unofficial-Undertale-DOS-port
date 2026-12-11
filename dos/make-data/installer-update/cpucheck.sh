#!/usr/bin/env bash
# Run the Linux installer on emulated older CPUs (QEMU user mode) before a release:
#   cpucheck.sh INSTALLER [DOS_FOLDER]   it must start, and --check DOS_FOLDER must pass, on both CPUs
#   cpucheck.sh --run INSTALLER ARGS...  run it with ARGS on both CPUs (e.g. a selftest.py copy and a DOS folder)
# EPYC-Rome = AMD Zen 2 (AVX2, no AVX-512), Nehalem = Intel 2008 (SSE4.2, no AVX). Needs qemu-user, objcopy, python3.
# 6.24 to 6.46 crashed on both: their bundle carried an AVX-512 zlib from the build PC (HANDOVER.md, 6.46.1).
set -euo pipefail
mode=check; [ "${1:-}" = --run ] && { mode=run; shift; }
inst=$(realpath "$1"); shift
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
home="$work/_MEI$(printf %08x $$)CpUchk"     # the bootloader insists on its own folder name, in TMPDIR
mkdir -m 700 "$home"
objcopy --dump-section pydata="$work/pkg" "$inst"
python3 "$here/unpack.py" "$work/pkg" "$home" >/dev/null
run() {   # the bootloader's child process with the environment its parent would give it, all under QEMU
    qemu-x86_64 -cpu "$cpu" -E LD_LIBRARY_PATH="$home" -E _PYI_APPLICATION_HOME_DIR="$home" -E _PYI_ARCHIVE_FILE="$inst" \
        -E _PYI_PARENT_PROCESS_LEVEL=0 -E TMPDIR="$work" "$inst" "$@" 2> >(grep -v "TCG doesn't support" >&2)
}
status=0
for cpu in EPYC-Rome Nehalem; do
    if [ $mode = run ]; then
        if run "$@"; then echo "$cpu: exit 0"; else echo "$cpu: FAILED"; status=1; fi
        continue
    fi
    if run --help >/dev/null; then echo "$cpu: starts"; else echo "$cpu: FAILS TO START"; status=1; continue; fi
    if [ $# -gt 0 ]; then
        folder=$(realpath "$1")
        if out=$(run --check "$folder"); then echo "$cpu: $(tail -1 <<< "$out")"; else echo "$cpu: --check FAILED"; status=1; fi
    fi
done
exit $status
