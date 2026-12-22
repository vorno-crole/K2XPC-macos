#!/bin/bash
# Starts K2XPC on macOS (docs/MACOS.md, "How to run"). usage: tools/macos/play.sh UPDATE_FOLDER [USER_FOLDER]
#   UPDATE_FOLDER  update 1.29's folder (BCES00081 or BCUS98116), holding USRDIR/EBOOT.elf and update 1.28's data
#   USER_FOLDER    saves, settings and the graphics cache; default: userdata beside this checkout (ignored by git)
# The disc: KZ_DISC names its folder (the one holding PS3_GAME), for example a mounted ISO: KZ_DISC=/Volumes/PS3VOLUME.
# Build first (cmake/macos.cmake); the shaders once: tools/shaders/prepare.py, as docs/MACOS.md shows.
# The game's own switches (KZ_MUTE=1, KZ_SHOT=n, ...) pass through.
set -e; cd "$(dirname "$0")/../.."
[ -n "$1" ] || { sed -n '2,8p' "$0"; exit 1; }
UPDATE="$1"; USERDIR="${2:-userdata}"
[ -f "$UPDATE/USRDIR/EBOOT.elf" ] || { echo "no USRDIR/EBOOT.elf in $UPDATE (it must be decrypted)"; exit 1; }
[ -n "$KZ_DISC" ] || { echo "KZ_DISC must name the disc's folder (the one holding PS3_GAME), for example /Volumes/PS3VOLUME for a mounted ISO"; exit 1; }
[ -d "$KZ_DISC/PS3_GAME" ] || { echo "no PS3_GAME in $KZ_DISC: is the ISO mounted?"; exit 1; }
[ -x build/mac/rel/kz2 ] || { echo "build/mac/rel/kz2 is missing: build it first (docs/MACOS.md)"; exit 1; }
[ -f gamedata/shaders/programs.bin ] || { echo "gamedata/shaders/programs.bin is missing: prepare the shaders first (docs/MACOS.md)"; exit 1; }
mkdir -p "$USERDIR"
export KZ_PROGRAMS="${KZ_PROGRAMS:-$PWD/gamedata/shaders/programs.bin}" KZ_GPU_CACHE="${KZ_GPU_CACHE:-$PWD/build/mac/gpu}" KZ_BUGS="${KZ_BUGS:-$USERDIR/bug_reports}"
echo "Killzone 2 is running. Its log: $USERDIR/last_run.log"
exec build/mac/rel/kz2 "$UPDATE/USRDIR/EBOOT.elf" "$USERDIR" 2> "$USERDIR/last_run.log"
