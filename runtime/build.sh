#!/bin/bash
# Builds the runtime with devkitPro's MSYS shell:
#   C:\Modding\3ds\devkitPro\msys2\usr\bin\bash.exe -l <path to this file> [make arguments]
# DEVKITPRO is set to the install's real location (its MSYS /opt/devkitpro mount may be stale).
export DEVKITPRO=/c/Modding/3ds/devkitPro
export DEVKITARM=$DEVKITPRO/devkitARM
cd "$(dirname "$0")" || exit 1
make "$@" 2>&1 | grep -v -E '^\s+\||^\s+\^|^\s*[0-9]+ \|'
exit "${PIPESTATUS[0]}"
