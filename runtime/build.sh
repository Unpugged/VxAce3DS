#!/bin/bash
# Builds the runtime with devkitPro's MSYS shell:
#   C:\Modding\3ds\devkitPro\msys2\usr\bin\bash.exe -l <path to this file> [make arguments]
# DEVKITPRO is set to the install's real location (its MSYS /opt/devkitpro mount may be stale).
export DEVKITPRO=/c/Modding/3ds/devkitPro
export DEVKITARM=$DEVKITPRO/devkitARM
cd "$(dirname "$0")" || exit 1
# Stamp the runtime with its git commit; main.c is touched so line 1 of the log is never stale.
export RUNTIME_GIT=$(git -c core.autocrlf=true describe --always --dirty 2>/dev/null || echo unknown)
# ...and with the commit of the code it shares with the other engine (PugRpgRuntime).
PUG=${PUG_DIR:-../../PugRpgRuntime}
RUNTIME_GIT="$RUNTIME_GIT+shared-$(git -C "$PUG" rev-parse --short HEAD 2>/dev/null || echo unknown)"
[ -z "$(git -C "$PUG" status --porcelain 2>/dev/null)" ] || RUNTIME_GIT="$RUNTIME_GIT-dirty"
touch source/main.c
# Branch counts for profile-guided optimization go next to the objects they belong to (tools/pgo.md).
[ -d pgo/build ] && mkdir -p build && cp -r pgo/build/. build/
make "$@" 2>&1 | grep -v -E '^\s+\||^\s+\^|^\s*[0-9]+ \|'
exit "${PIPESTATUS[0]}"
