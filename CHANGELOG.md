# Changelog

What changed in the VxAce3DS runtime, newest first. Every change gets a line here when it is
committed. Hardware results for each test build are in [TEST_RESULTS.md](TEST_RESULTS.md).

## Unreleased (on master)

- Each build logs to its own folder, `sd:/rpgcia/logs/<build label>/` (`log.txt` and `profile.txt`), so several
  games can be tested in a row and copied off together. The three launches before the last one are kept
  as `log-1.txt` (newest) to `log-3.txt`. Before, every game wrote `sd:/rpgcia/vxace3ds/log.txt`.
- Screen button: fit, widen or stretch the game picture on the top screen (not tested on hardware yet).
- BLACK SOULS II fits in memory: one address range for the heap, big PNGs read row by row, 24/32-bit WAV
  files play.
- Planes are drawn by repeating one sprite on the GPU instead of tiled copies.
- The rgss3a archive reader moved to RpgPug, which now unpacks archives at build time.
- MP3 files, long sound effects and Ogg files with embedded pictures play.
- Sprite tones, waves, picture transitions and radial blur are drawn like RGSS3; tiles are grouped by
  texture.
- The Ruby 1.9 features that VX Ace scripts use are filled in.

## Stable v3 (v3-fix4, 2026-12-14)

Close to native speed in LonaRPG's tutorial.

- v3-fix4: busy game scripts are compiled to ARM code (a JIT for mruby).
- v3-fix3: more shortcuts in the script interpreter.
- v3-fix2: drawing moved to the second processor core.
- v3-fix1: profile-guided -O3 build.
- v3-fix0: the game's Windows calls are answered in C.
- v2-fix2: saving and loading work, including saves copied from the PC.
- v2-fix1: cheaper method calls in mruby; direct Array and Hash iterators.
- v2-fix0: Controls panel on the bottom screen (remap keyboard keys or an Xbox controller).

## Stable v2 (fix7, 2026-12-13)

Runs smoothly on hardware: 69 s load, 17-24 FPS walking, no crash.

- fix7: native keyboard polling.
- fix6: game scripts loaded through eval are optimized.
- fix5: late frames don't wait for the next screen refresh.
- fix4: short garbage collections instead of full stops.
- fix3: lookup caches sized for a real game.
- fix2: scripts are compiled in memory instead of cached on the SD card.
- fix1: a symbol table that scales, so name lookups stop scanning every symbol.
- fix0: compiled evals stay in memory instead of being reread from the SD card.

## Stable v1 (fix15b, 2026-12-08)

First build to reach LonaRPG's main window on hardware.

- fix15b: the CIA's build label is logged on line 1 of log.txt.
- fix15: app memory is raised to 124 MB before the heap is set up; 32 MB of graphics memory.
- fix14: the runtime raises its own memory limit to 124 MB on a New 3DS.
- fix13: file reads in chunks (fixes Map087); native JSON decoding.
- fix11: more memory for the main heap.
- Earlier (2026-12-05 to 12-06): load-time profiler; the granted memory mode is logged; missing textures
  show magenta; allocations hardened against running out of memory; per-tile texture sync and eviction;
  a worker thread on the second core for pixel loops; texture thrashing fixed; 16-bit textures.
