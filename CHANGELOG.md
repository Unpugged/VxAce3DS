# Changelog

What changed in the VxAce3DS runtime, newest first. Every change gets a line here when it is
committed. Hardware results for each test build are in [TEST_RESULTS.md](TEST_RESULTS.md).

## Unreleased

- Test builds can record where the time goes (the Record button; `perf_ruby.c` reads the Ruby call stack). Run in Azahar with
  Princess & Conquest, not on hardware yet. Without a recording running, a frame does one extra check.
- Start-up, closing, the log and the build and emulator scripts come from PugRpgRuntime. After pulling this, delete
  `runtime/build` once: its old dependency files point at the moved sources.
- Fixed: builds with `HEAPCHECK=1` lost the `calloc` wrapper (a missing space in the linker options), so they used memory
  differently from normal builds. That includes the test build that became stable v4.
- Built from PugRpgRuntime: the bottom screen, loading screen, screenshots, save folder and memory allocators are no longer
  copies here. The compiled code is identical to before. Line 1 of the log also names the shared code's commit.

## Stable v4 (vxace3ds_pnc_exit-check_2, 2026-12-31)

Princess & Conquest on hardware: the map zoom works, scripts are faster, the world map has its ground, and the game
closed from the HOME Menu without a crash.

- A test build (`make HEAPCHECK=1`, `source/heapcheck.h`) reads the system's list of free memory every frame and after
  every freed block while closing, and logs the first damage, to find the crash on closing. Off in normal builds. The log
  also notes the HOME Menu and sleep, and how long each save and file write takes.
- Scripts run faster: a frame of Princess & Conquest's tavern takes 64 ms instead of 81 in Azahar (scripts 57-65 ms
  instead of 75). Not tested on hardware. 92 small cases give the same results interpreted, compiled and in desktop Ruby.
  - In compiled code (`jit.c`, `jit_stubs.s`): array elements, `yield`, variables of the method around a block, optional
    arguments, `super` without a list, and `case` with numbers, names and strings no longer go through the interpreter's C.
    Methods of up to 30000 bytes of bytecode are compiled, instead of 6000.
  - Hashes with arrays as keys, like RPG Maker's self switches, compare them without a method call per element (mruby).
  - `Array#include?` is in C, and `Array#each` is written so that it compiles better.
- The log names each step of closing the game before it starts, to find the crash on closing from the HOME Menu (Princess &
  Conquest, hardware).
- For tests: `test.rb` next to `log.txt` runs once when the game's main loop starts; `run_cia.ps1 -Until` takes a pattern.
- Map zoom: a slider in the Screen panel makes the map bigger around the player, up to one game pixel per screen pixel,
  while windows, pictures and counters stay whole. Off by default, kept per game (`rgss/zoom.c`). It also draws less:
  2-4 ms instead of 7 for Princess & Conquest's tavern. A game doesn't say which sprites belong to the map, so that is
  worked out: everything in the tilemap's viewport, sprites that keep a map character, sprites that first show up on one
  (damage numbers), and blended sprites over the whole screen (lights). Not tested on hardware.
- `run_cia.ps1 -Gdb <port>`, and the log says "Test input: done" ten seconds after the last scripted press.
- Princess & Conquest's world map has its ground (hardware: black). It is one 2880x3072 picture, with an overlay of the
  same size on top: 34 MB each, unpacked. PNGs of 6 MB and more are now kept as compressed squares of 128x128, and only
  those on screen are unpacked (`bigpic.c`): the two take 2.3 MB. All 302 such pictures of the game were checked on a
  PC: squares of up to 256 colours come back exactly, others with the colours of a 16-bit texture; the biggest needs
  7 MB.
- `Game_Map#tile_id`, `layered_tiles` and `layered_tiles_flag?` run in C if the game has them exactly as RPG Maker wrote
  them, which is checked on the bytecode (`stock.c`). Opening Princess & Conquest's world map takes 51 s in Azahar
  instead of 124, most of it still its action system's scan of every cell. No change in frame rate in the tavern.
- An ASCII pug on the top screen while a game loads, instead of a plain colour (`bootpug.c`, the same file in both
  runtimes). It stays until the game draws its first picture.
- Branch counts (`runtime/pgo`) recorded again, in LonaRPG: since the 24-bit jumps for Princess & Conquest the interpreter's
  main loop no longer matched the old ones and was compiled without them. Same speed in Azahar, which doesn't count cache
  misses; not measured on hardware.
- LonaRPG's freezes in fights (hardware: 2-3 s each). Every hit can make the game put a whole character sheet together
  again from 6-10 sheets of 1.5 MB. `Bitmap#blt` did two 64-bit divisions per pixel even at the original size, and the
  sheets had to be read from the SD card again each time. Now (`blit.c`): no division per pixel, transparent parts are
  passed over, sheets dropped for lack of memory are kept packed (about 27 to 1) and drawn straight from that. Packing
  happens in the picture's own buffer, so it works with no memory left. The packed copies are then moved into small gaps, and
  gathered when a big picture needs room in one piece (else a map could turn magenta with 29 MB free). Same pixels as before in 33,000 random copies.
  In Azahar the title's town is built in 30 s instead of 96.
- When memory is short, small PNGs are read row by row too (faster readers are used otherwise), and only as much is
  given up as the picture needs.
- Princess & Conquest's blue area (hardware): the frame is now drawn into a target only as tall as the game (800x608:
  1024x616, not 1024x1024, where a New 3DS drew nothing in the top 128 rows). It fits in VRAM at 32 bits too, so the
  16-bit frame is only a fallback, and that one now clears to black instead of blue.
- Memory on hardware: no big block was ever mapped below `0x0E000000` there, in any game, while the emulator does it
  freely. Most likely the 3DS refuses a range that crosses that address. The allocator now maps such a range in two
  calls, so big pictures no longer end up in the ordinary heap, where they left 25-32 MB of unusable gaps. The log
  counts maps that are still refused. `heap` and `pagealloc` are now the same files as in RpgMV3DS.
- The bottom screen (Controls, Screen, Screenshot, loading bar) is now the same code as in RpgMV3DS: `controls`,
  `ctlpanel`, `loadscreen` and `screenshot`, with this engine's own parts in `host.h`. Every build has all three
  buttons. The Sharp switch (branch `wide-top`) is not part of it: on hardware only half the picture shows.
- Test hook: `autoinput.txt` can tap the bottom screen (`<seconds> TOUCH <x> <y>`).
- Screenshot button on the bottom screen (branch `screenshot`, not tested on hardware): saves what the top
  screen shows as a BMP in `sd:/rpgcia/screenshots`, read from the buffer the screen is showing, with no redraw.

Princess & Conquest (branch `pnc`, reaches its title screen and a new game in the emulator; not tested on hardware):

- Methods with up to 1023 local variables compile (mruby allowed 255).
- Methods whose jumps don't fit mruby's 16-bit offsets (a `case` thousands of lines long) are compiled
  again with a new 24-bit jump instruction, OP_JMPW. Only those methods use it.
- `break`/`next` in a `while` loop past the first 32 KB of a method compile.
- A data file over 4 MB keeps its common event lists on disk until each one is used (PnC's
  CommonEvents.rvdata2: 18 MB, 523,000 commands). The game still sees normal arrays.
- A screen too big for a 32-bit frame texture in VRAM (800x608) uses a 16-bit one instead.
- `Dir.entries` and `Dir.open` of a path starting with `./` no longer cut letters off the names.
- `String#crypt`, the DES crypt(3) of Ruby 1.9, with the same results as on the PC.
- Files a script opens for appending stay open: logging every frame no longer costs several SD card
  operations a frame.
- `Marshal.load(file)` reads only the object at the file's position (scanned for its end, then built once),
  not the rest of the file: a save screen reading headers no longer reads every whole save each time.
- `Bitmap#fill_rect` writes whole words, about 3 times faster for a full-screen fill.
- Test hook: `sd:/rpgcia/vxace3ds/autoinput.txt` presses buttons at given times (emulator runs).
- `runtime/tools/run_cia.ps1` stops only the Azahar it started and leaves Azahar's settings alone, so it can run
  next to other emulator runs; it can take screenshots of the Azahar window.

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
