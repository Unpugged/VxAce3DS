# Profile-guided optimization

The runtime and mruby are compiled with counts of how often each branch ran while playing (`runtime/pgo/*.gcda`),
so gcc optimizes the busy paths for speed (`-O3`, inlining, code layout) and the rest for size. Old or missing
counts are harmless: a function that has changed since is compiled without them.

To record new counts, for example after changing the interpreter:

1. Delete the objects (`runtime/build/*.o`, `third_party/mruby/build/3ds/**/*.o` and the library) and build mruby
   with `PGO=gen` in the environment, then the runtime with `build.sh PGO=gen`.
2. Package and run a game. It runs at about half speed and writes `sdmc:/rpgcia/vxace3ds/pgo.bin` every half minute.
   Play what should be fast: load a save, walk around, open menus.
3. `python tools/pgo_extract.py <pgo.bin>` replaces `runtime/pgo/`.
4. Delete the objects again and build as usual.

`PGO=off` gives a plain `-O2` build. The Azahar emulator counts instructions but not cache misses, so only a real 3DS
shows what these settings are worth.
