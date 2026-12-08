# Hardware test results

Each test CIA is run on the real New 3DS XL (Luma v13.3.3) with LonaRPG, after clearing dumps and
`sdmc:/rpgcia` on the SD card. "Music" means the game reached the opening/title menu music.

| Build | Commit | What changed / what the test checks, and why | Music | Load time | Crash | Notes |
|-------|--------|----------------------------------------------|-------|-----------|-------|-------|
| (early) | unknown | First build that ran the game. | yes | – | – | About 1 frame per 6 min. Exact commit never recorded. |
| fix10 | (pre-fix11 HEAD) | Accumulated "optimization" commits. | no | 713 s | `Script error: NoMemoryError` | Log: memory mode 6, application region 65536 KB (64 MB), even though the CIA asks for 124 MB. At the crash only 3 bitmaps (81 KB) were left to evict; the Ruby heap held 29 MB of live data. |
| fix11 | see git log | Gives memory back to the main heap. Linear heap 20 -> 12 MB (only ~6 MB was used); GC pace back to mruby's default (the 3x-during-loading tuning let the heap grow further before collecting); VxProf profiler off (it wraps many methods and keeps timing tables). Checks whether fix10's NoMemoryError came from these, and whether music is reached again in 64 MB mode. | pending | pending | pending | Check log for "Memory mode" line. |
