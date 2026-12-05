#!/bin/bash
# Packs the built runtime (vxace3ds.elf + .smdh + romfs/) into vxace3ds.cia with makerom.
# Run `build.sh` first. Usage: tools/make_cia.sh [unique id, default 0xFA3CE] [output, default vxace3ds.cia]
# Each game converted later needs its own unique id (0x00300-0xF7FFF is the homebrew range) or
# installing one CIA replaces another.
MAKEROM=${MAKEROM:-/c/Modding/3ds/makerom/makerom.exe}
cd "$(dirname "$0")/.." || exit 1
UNIQUE_ID=${1:-0xFA3CE}
OUT=${2:-vxace3ds.cia}
for f in vxace3ds.elf vxace3ds.smdh romfs; do
	[ -e "$f" ] || { echo "Missing $f: build first."; exit 1; }
done
rm -f "$OUT"
"$MAKEROM" -f cia -o "$OUT" -target t -exefslogo \
	-elf vxace3ds.elf -icon vxace3ds.smdh -rsf tools/cia.rsf \
	-DROMFS_DIR=romfs -DUNIQUE_ID="$UNIQUE_ID" || exit 1
ls -la "$OUT"
