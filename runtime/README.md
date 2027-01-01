# VX Ace runtime for New 3DS

## Status

| Piece | State |
|---|---|
| Skeleton (`source/`) | Builds with devkitPro (`C:\Modding\3ds\devkitPro`). Runs on a New 3DS with mruby 4.1.0: a real game (LonaRPG) is playable: 17-24 FPS walking around. See `../TEST_RESULTS.md`. |
| mruby | Built: `mrbc.exe` (host) and `libmruby.a` (3DS, 36 gems). One local patch, see `third_party/PATCHES.md`. |
| Input (`rgss/input.c`, `controls.c`, `ctlpanel.c`) | Done: RGSS3 keys, press/trigger/repeat timing, dir4/dir8, the keyboard and an Xbox controller as Windows games read them, and a touch-screen panel to remap all of it. See below. |
| Graphics (`rgss/graphics.c`, `sprite.c`, `bitmap.c`) | The game frame renders off-screen and is scaled onto the top screen, from a z-sorted draw list. Done: `Bitmap` (PNG/JPG/BMP, tiles over 512 px, CPU pixel ops), `Sprite`, `Viewport`, blend modes, color/flash, freeze/transition. The test scene runs at 60 fps. |
| Data (`rgss/marshal.c`, `table.c`, `io.c`, `source/ruby/20_rpg.rb`) | `Marshal` load/dump (byte-identical to MRI on the test data), `Table`, `load_data`/`save_data`, `File`/`Dir`, `Zlib`, the `RPG` classes. |
| mruby bindings (`rgss/ruby.c`, `source/ruby/*.rb`) | `Graphics`, `Input`, `msgbox`, `puts`/`print`/`p`, `Font`. The `.rb` files are compiled into the runtime with `mrbc` at build time. |
| Not yet | Text (`draw_text`), `Window`, `Tilemap`, `Plane`, audio (a silent stub), Win32API, Thread. |
| Save folder (`savepath.c`) | Reads `SavePath=` from `romfs:/rpgcia.ini` (RpgPug's manifest). Defaults to `sdmc:/rpgcia/saves`. |

## Building

**1. mruby, once.** Needs the portable Ruby in `tools\ruby` (RubyInstaller 4.0.10 7z, SHA-256 checked) and Visual
Studio's C++ tools:

```
runtime\build_mruby.cmd
```

mruby is a git submodule (`git submodule update --init --recursive`). The script applies our local changes
(`third_party\mruby-local.patch`) to it the first time it runs.

This produces:

- `third_party\mruby\build\host\bin\mrbc.exe`: the converter uses it to precompile scripts.
- `third_party\mruby\build\3ds\lib\libmruby.a`: linked into the runtime.

The gem list is in `mruby_config\3ds.rb`.

**2. The runtime:**

```
C:\Modding\3ds\devkitPro\msys2\usr\bin\bash.exe -l "/c/path/to/RpgPug/VxAce3DS/runtime/build.sh"
```

Both scripts expect devkitPro in `C:\Modding\3ds\devkitPro`. If yours is elsewhere, set `DEVKITPRO_WIN` for
`build_mruby.cmd` and edit `DEVKITPRO` at the top of `build.sh`.

`build.sh` passes its arguments to `make` (for example, `clean`).

The output is `vxace3ds.3dsx` (for the Homebrew Launcher) and `vxace3ds.elf` (for makerom).

- **Without libmruby:** it's a test shell. Buttons light up on the top screen, presses are logged on the bottom
  screen, and START quits.
- **With libmruby:** it runs `romfs:/main.mrb`, else `romfs:/main.rb`, else a built-in self-test. To quit the
  self-test, hold A+B+Y.

**Test RomFS.** `romfs/` holds the runtime's own tests: `main.rb` runs `tests/data.rb` and then the sprite scene in
`tests/sprites.rb`. All the test files are generated rather than taken from a game:

```
tools\ruby\bin\ruby.exe tools\make_test_data.rb    # Marshal test files, written by real Ruby
powershell -File tools\make_test_images.ps1          # test images
```

## Controls

The **Controls** button in the corner of the bottom screen opens a panel over the whole screen (the game pauses until
the X is tapped). The selected tab is the device the game sees:

- **Keyboard:** a picture of a keyboard, with each key's 3DS buttons in yellow. *Numpad...* has the remaining keys.
- **Xbox controller:** the same for a controller. Games that read XInput switch to their gamepad mode; games that only
  use RGSS3's `Input` see RPG Maker's standard gamepad buttons.

Tap a key, then press the 3DS button that should do it. A key can have several buttons, and a button several keys. The
choices are saved for each game in `sdmc:/rpgcia/controls/<title id>.ini` (plain text; deleting it restores the defaults).

These files are in PugRpgRuntime, shared with RpgMV3DS: `controls.c` holds the mapping and answers the game's questions (`GetKeyboardState`, `XInputGetState`, RGSS3 keys);
`ctlpanel.c` draws the panel. `data/padart.bin` is the controller picture, drawn by `tools/make_pad_art.py`.

Keyboard defaults:

| 3DS | RGSS key | PC equivalent | Usual use |
|---|---|---|---|
| A | `:C` | Z / Enter | Confirm |
| B, START | `:B` | X / Esc | Cancel, menu |
| Y | `:A` (and `:SHIFT`) | Shift | Dash |
| X | `:X` | A | Game-specific |
| ZL / ZR | `:Y` / `:Z` | S / D | Game-specific |
| L / R | `:L` / `:R` | Page Up / Page Down | Previous / next page |
| SELECT | `:CTRL` | Ctrl | Game-specific |
| D-pad, Circle Pad | Directions | Arrows | Move |

## Design

## Target

**New 3DS / New 2DS only.** VX Ace games are Ruby-heavy: every frame runs `update` on every window, sprite and
event in interpreted Ruby. The old 3DS's 268 MHz CPU and 64 MB for apps aren't enough. The runtime uses:

- the 804 MHz clock with L2 cache enabled;
- the 124 MB or 178 MB memory mode;
- the second core for audio decoding.

## Layers

```
 game scripts (mruby bytecode, precompiled on PC)
 ─────────────────────────────────────────────────
 RGSS3 API (C, bound into mruby)
   Bitmap · Sprite · Plane · Tilemap · Window · Viewport · Color · Tone · Rect · Table · Font
   Graphics · Input · Audio · RPG::* data classes · Marshal · load_data/save_data · rgss_main
 ─────────────────────────────────────────────────
 Platform (C)
   citro3d renderer · ndsp audio (OGG Vorbis via tremor, WAV) · HID input + touch · RomFS + SD saves
```

## Key decisions

### Ruby VM: mruby (recommended) or a port of MRI 1.9

VX Ace ships Ruby 1.9.2. mkxp-z, the main open-source RGSS reimplementation, uses MRI, which is the most
compatible choice but large and slow to start on a 3DS. **mruby** is built for embedding. It runs precompiled
bytecode, so no parser ships on the device, and its memory use is much smaller.

mruby gaps the analyzer looks for, and how to close each:

| Gap | Approach |
|---|---|
| No `Thread` | Cooperative shim: run the thread's block as a Fiber stepped once a frame. LonaRPG needs this. |
| `eval` of strings | Ship the mruby compiler (`mruby-compiler` gem, about 300 KB). Needed by LonaRPG and P&C. |
| `Marshal` | Written in C against the same format as `src/VxAce.Core/Ruby/MarshalReader.cs`. Saves must round-trip. |
| Regexp | `mruby-onig-regexp` gem (Onigmo, the same engine as Ruby 1.9) |
| String encodings | Treat everything as UTF-8, which VX Ace scripts already are. |
| `Win32API` | A Ruby class whose `call` dispatches to C stubs for the calls in `NativeCallCatalog` (keys, window no-ops, INI files, timing). Unknown calls return 0 and log. |

If real games turn out to rely on Ruby 1.9 behaviour mruby can't reproduce, the fallback is MRI 1.9 with the
same RGSS layer. The RGSS layer is the bulk of the work either way.

### Screen

The games render at 544×416 (default) up to 800×608. The 400×240 top screen means a 39–62% scale, so text is hard
to read. The plan:

- Render the game at its native size into an off-screen texture.
- Show it on the top screen, scaled to fit (optional: 800×240 wide mode, which doubles horizontal detail).
- Use the bottom screen as a magnifier/second view, or for the touch menu.

### Memory

The decoded size of every image ranges from 0.9 GB to 23 GB across the test games. Nothing like that fits, so:

- Images are decoded on demand.
- An LRU cache with a fixed budget (about 60 MB) evicts old ones; `Cache` (the RGSS module) already reuses bitmaps.
- Images over 1024 px become multiple textures.
- `Bitmap` pixel ops (`blt`, `fill_rect`, `draw_text`, `blur`) run on the CPU into a linear buffer that's re-uploaded
  when dirty. Blur is slow, so it gets a cheap box-blur approximation.

### Video

Three of the four test games call `Graphics.play_movie`, and BLACK SOULS II ships an `.ogv`. The first version
skips movies (`play_movie` returns at once). The converter can later re-encode them to a 3DS-friendly format
(MJPEG or a pre-scaled Theora at 400×240).

### Saves

Saves go to the folder from `romfs:/rpgcia.ini` (`SavePath=`), written by RpgPug. That gives the same
custom save location as the RPG Maker 2000/2003 CIAs. `Save##.rvdata2` files are standard Marshal, so PC saves
copy across unchanged.

## Order of work

1. Skeleton: citro2d window, HID, RomFS, mruby running bytecode from RomFS.
2. `Bitmap` and `Sprite`, then `Graphics.update` with frame pacing, so a title screen draws.
3. Marshal, `load_data` and RPG data classes, so the default scripts reach `Scene_Title`.
4. `Window` (skin rendering) and `Font` (stb_truetype + a bundled font), so menus work.
5. `Tilemap` (autotiles, priority layers), then `Plane`, `Viewport` and tone/flash, so maps work.
6. Audio (BGM/BGS/ME/SE over ndsp on the second core).
7. Win32API stubs and Thread shim, then test against the real games, starting with BLACK SOULS.
