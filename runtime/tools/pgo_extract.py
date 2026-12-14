"""Splits the branch counts that a PGO=gen runtime writes (pgo.bin on the SD card) into runtime/pgo/.

    python tools/pgo_extract.py <pgo.bin>

Each .gcda is named after its object file: build/vm.o under runtime/ -> pgo/build/vm.gcda, and
third_party/mruby/build/3ds/src/vm.o -> pgo/mruby/src/vm.gcda. Files whose code never ran are left out.
"""
import pathlib, shutil, struct, sys

root = pathlib.Path(__file__).resolve().parent.parent
out = root / "pgo"
data = pathlib.Path(sys.argv[1]).read_bytes()
if out.exists():
    shutil.rmtree(out)

pos = kept = total = 0
while pos < len(data):
    end = data.index(b"\0", pos)
    name = data[pos:end].decode().replace("\\", "/")
    (size,) = struct.unpack_from("<I", data, end + 1)
    pos = end + 5 + size
    body = data[end + 5:pos]
    total += 1
    for mark, sub in (("/mruby/build/3ds/", "mruby"), ("/runtime/build/", "build")):
        if mark in name:
            dest = out / sub / name.split(mark, 1)[1]
            break
    else:
        print("skipped", name)
        continue
    # 16 bytes of header (gcc 12 and later), then records; a record of counters that are all zero has a negative length.
    ran, p = False, 16
    while p + 8 <= len(body):
        tag, length = struct.unpack_from("<Ii", body, p)
        p += 8
        if tag == 0x01A10000 and length > 0:
            ran = True
        p += max(length, 0)
    if not ran:
        continue
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(body)
    kept += 1
print(f"{kept} of {total} files had code that ran")
