# VxAce3DS

Converts RPG Maker VX Ace games to New 3DS CIAs. It has two halves:

| Part | Language | Status |
|---|---|---|
| **PC converter** (`src/`): reads the game, analyses it, and will repack it for the runtime | C# / .NET 9 | Reading and analysis work. Repacking isn't written yet. |
| **3DS runtime** (`runtime/`): an RGSS3 reimplementation that runs the game's Ruby scripts | C / C++ (devkitPro) | Design only; see [runtime/README.md](runtime/README.md) |

The CIA packaging (icon, banner, title ID, save folder, makerom) will reuse `RpgCiaBuilder.Core` from
`../RpgCiaBuilder`, which this project already references.

## Build

```
dotnet build VxAce3DS.sln
```

The CLI is built to `src/VxAce.Cli/bin/Debug/net9.0-windows/vxace.exe`.

## Commands

```
vxace analyze <game-or-folder-of-games>... [--out report.md]
vxace scripts <game> [--show <n>]
vxace extract <game> <output-folder>
```

- **analyze** never writes to the game folder. Give it one game, several, or a parent folder; it finds games up to
  two levels down. It reports:
  - screen size;
  - script sections, including `.rb` files a game loads from disk itself;
  - Win32API calls, classified by what the runtime must do about each;
  - Ruby features mruby lacks;
  - movies, MIDI, oversized textures, and the decoded-image memory budget;
  - a verdict.
- **scripts** lists the sections in load order, or prints one.
- **extract** unpacks `Game.rgss3a` and writes each script section as a numbered `.rb` file. Use an output folder
  outside the game.

## What's in `src/VxAce.Core`

| Folder | Contents |
|---|---|
| `Archives/Rgss3aArchive.cs` | RGSS3A (`Game.rgss3a`) reader: XOR-keyed index and per-file stream decryption |
| `Ruby/MarshalReader.cs` | Ruby Marshal 4.8 reader for `.rvdata2` (all types, object/symbol links, string encodings) |
| `Game/VxAceGame.cs` | One view over loose files plus the archive (the archive wins, as in RGSS) |
| `Game/ScriptsFile.cs` | `Scripts.rvdata2`: `[id, name, zlib(code)]` sections |
| `Analysis/` | `CompatibilityAnalyzer`, the Win32API `NativeCallCatalog`, report model, Markdown writer |

## Severity levels

- **Blocker:** native code that can't run on 3DS and isn't a known stub (an unknown custom DLL).
- **Major:** the runtime needs a specific, non-trivial feature: Theora video, threads, `Fiddle`, raw memory
  tricks, very high resolutions, or Ruby loaded from disk.
- **Minor:** a small shim or a no-op: keyboard and window calls, INI files, Steam, Fibers, blur, big textures.
- **Info:** worth knowing, such as bundled fonts or DLLs no script names.

Feature rules only scan the game's own code. Default RGSS sections, such as `Game_Interpreter` using Fibers and
`play_movie`, are baseline runtime requirements, not findings.

## Results for the current test games

See [reports/your-four-games.md](reports/your-four-games.md). None has a blocker. In order of effort:

1. **BLACK SOULS**: one major item (a movie call).
2. **BLACK SOULS II**: 2 more majors, a movie and 30k custom lines.
3. **Princess & Conquest**: 800×608 screen and 43k custom lines.
4. **LonaRPG**: about 1,250 `.rb` files loaded with `eval` at startup, plus threads, Fiddle and memory calls.

## Next steps

1. Install devkitPro (`3ds-dev`) and start the runtime skeleton: window, input, a sprite on screen, and mruby running
   `p "hello"`. See the runtime design doc.
2. Converter `pack` command:
   - precompile every script section (and any loose `.rb`) to mruby bytecode with `mrbc`;
   - convert `.rvdata2` Marshal data to a compact format the runtime loads quickly;
   - re-encode oversized PNGs as tiled textures;
   - downmix and resample audio;
   - hand the result to `RpgCiaBuilder.Core` to build the CIA.
