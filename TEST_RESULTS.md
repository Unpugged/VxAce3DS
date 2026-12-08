# Hardware test results

Each test CIA is run on the real New 3DS XL (Luma v13.3.3) with LonaRPG, after clearing dumps and
`sdmc:/rpgcia` on the SD card. "Music" means the game reached the opening/title menu music.

| Build | Commit | What changed / what the test checks, and why | Music | Load time | Crash | Notes |
|-------|--------|----------------------------------------------|-------|-----------|-------|-------|
| (early) | unknown | First build that ran the game. | yes | – | – | About 1 frame per 6 min. Exact commit never recorded. |
| fix10 | 278463f | Accumulated "optimization" commits. | no | 713 s | `Script error: NoMemoryError` | Log: memory mode 6, application region 65536 KB (64 MB), even though the CIA asks for 124 MB. At the crash only 3 bitmaps (81 KB) were left to evict; the Ruby heap held 29 MB of live data. |
| fix11 | 97372db | Gives memory back to the main heap. Linear heap 20 -> 12 MB (only ~6 MB was used); GC pace back to mruby's default (the 3x-during-loading tuning let the heap grow further before collecting); VxProf profiler off (it wraps many methods and keeps timing tables). Checks whether fix10's NoMemoryError came from these, and whether music is reached again in 64 MB mode. | pending | pending | pending | Check log for "Memory mode" line. |
| fix12 (emu) | – | fix11 run in Azahar in 64 MB mode (`--system-mode-ext Legacy`), so a test takes minutes instead of a 20-minute hardware round trip, with the same memory limit as the hardware log showed. | no | – | `marshal data too short` (Map087) | The 3DS SD read returned fewer bytes than asked for one large file, so the map data was cut short. |
| fix13 (emu) | (this commit) | Reads files through a 64 KB bounce buffer in pieces, retrying short reads (fixes the Map087 failure). Native JSON.decode, to speed up loading LonaRPG's many JSON files. Checks whether loading gets past the maps in 64 MB mode. | no | 292 s | – | Map set up at 545 s; ran at ~3.5 FPS. At 607 s the top screen went magenta: `texture allocation failed (out of linear memory)`. Only ~5.4 MB of the 12 MB graphics (linear) memory was free for pictures, and the first scene needs more. Normal memory was fine (packing freed 42 MB at 605 s). |
