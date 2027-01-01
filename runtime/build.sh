#!/bin/bash
# Builds the runtime with devkitPro's MSYS shell:
#   C:\Modding\3ds\devkitPro\msys2\usr\bin\bash.exe -l <path to this file> [make arguments]
cd "$(dirname "$0")" || exit 1
PUG=${PUG_DIR:-../../PugRpgRuntime}
[ -f "$PUG/tools/build.sh" ] || { echo "PugRpgRuntime is missing at $PUG. In RpgPug: git submodule update --init --recursive"; exit 1; }
. "$PUG/tools/build.sh"
# Branch counts for profile-guided optimization go next to the objects they belong to (tools/pgo.md).
[ -d pgo/build ] && mkdir -p build && cp -r pgo/build/. build/
build "$@"
