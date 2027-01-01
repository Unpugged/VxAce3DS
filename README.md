# VxAce3DS

Converts RPG Maker VX Ace games to New 3DS CIAs. It has two halves:

| Part | Language | Status |
|---|---|---|
| **PC converter** (`src/`): reads a game and reports what the runtime needs for it | C# / .NET 9 | Works. RpgPug does the packaging. |
| **3DS runtime** (`runtime/`): an RGSS3 reimplementation that runs the game's Ruby scripts | C / C++ (devkitPro) | Stable v5: LonaRPG plays on a New 3DS at close to full speed, slower in crowded areas. See [runtime/README.md](runtime/README.md) and [TEST_RESULTS.md](TEST_RESULTS.md) |

[RpgPug](https://github.com/Unpugged/RpgPug) packages games with this runtime as CIAs (icon, banner, title ID, save
folder, makerom), and includes this repo as a submodule. Clone RpgPug rather than this repo on its own: the analyzer
references `RpgPug.Core` from the parent folder.

```
git clone --recurse-submodules https://github.com/Unpugged/RpgPug
```

What this runtime has in common with its MV sibling, [RpgMV3DS](https://github.com/Unpugged/RpgMV3DS), moves to
[PugRpgRuntime](https://github.com/Unpugged/PugRpgRuntime) step by step. The runtime needs that repo next to this one,
as in RpgPug, or `make PUG_DIR=<path>`.

To build only the runtime, without RpgPug, get both repos; clone with `--recurse-submodules` to get mruby.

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
