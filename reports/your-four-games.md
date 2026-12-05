# VX Ace → 3DS compatibility report

| Game | Verdict | Blockers | Major | Minor | Custom script lines | Size |
|---|---|---:|---:|---:|---:|---:|
| BLACK SOULS | Possible, once the runtime supports the major items below | 0 | 1 | 8 | 14,380 | 1005.7 MB |
| BLACK SOULS II full ver. | Possible, once the runtime supports the major items below | 0 | 3 | 10 | 30,445 | 2.58 GB |
| B.0.10.4.1 | Possible, once the runtime supports the major items below | 0 | 9 | 19 | 197,642 | 745.6 MB |
| Princess & Conquest | Possible, once the runtime supports the major items below | 0 | 3 | 18 | 43,087 | 2.25 GB |

## What the runtime needs for all of these

- **Major · Display:** Princess & Conquest
- **Major · Native code:** B.0.10.4.1; Princess & Conquest
- **Major · Ruby:** BLACK SOULS II full ver.; B.0.10.4.1; Princess & Conquest
- **Major · Video:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1
- **Minor · Audio:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1; Princess & Conquest
- **Minor · Display:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1
- **Minor · Files:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1; Princess & Conquest
- **Minor · Graphics:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1; Princess & Conquest
- **Minor · Input:** B.0.10.4.1; Princess & Conquest
- **Minor · Native code:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1; Princess & Conquest
- **Minor · Ruby:** BLACK SOULS; BLACK SOULS II full ver.; B.0.10.4.1; Princess & Conquest
- **Minor · Size:** BLACK SOULS II full ver.; Princess & Conquest

## BLACK SOULS

`C:\Users\19196\Desktop\misc\Translate\New folder\Rpgmaker games\BLACK SOULS`

**Verdict:** Possible, once the runtime supports the major items below

| | |
|---|---|
| Data | Packed in Game.rgss3a (824 files) |
| Screen | 640×480 (Graphics.resize_screen in "EX WINDOW"); 50% scale on the 400×240 top screen |
| Scripts | 166 sections; 56 custom (14,380 lines) |
| Script packs ($imported) | A1_Common_Script, A1_Name_Window, cyanic-SteamUserStatsLite, ShowEnemyStatus |
| Images | 1,056 (233.0 MB on disk, 892.2 MB if all decoded) |
| Audio | 428 OGG, 44 WAV, 0 MIDI, 14 other (592.3 MB) |
| Maps / movies / fonts | 150 / 0 / 3 |
| Total size | 1005.7 MB |

### Findings

- **Major** · Video: Plays movies (Graphics.play_movie); needs an Ogg Theora decoder on 3DS. *(in A1共通スクリプト)*
- **Minor** · Ruby: Evaluates Ruby code from strings at runtime, so the compiler must ship on the 3DS. *(in 71 Game_Battler フレーム更新, 戦闘終了時戦闘不能解除)*
- **Minor** · Ruby: Uses Fibers (mruby has them via a gem). *(in メッセージスキップ)*
- **Minor** · Files: Reads/writes files directly; paths must map to RomFS/SD card. *(in A1共通スクリプト)*
- **Minor** · Native code: Steam integration (24 Win32API calls into steam_api); stub out, achievements don't exist on 3DS. *(in steam_acheivement)*
- **Minor** · Ruby: 14,380 lines of custom scripts; precompile to bytecode during conversion.
- **Minor** · Display: Runs at 640×480 (default is 544×416). On the 400×240 top screen that's 50% scale.
- **Minor** · Audio: 14 audio file(s) in unusual formats (not OGG/WAV/MIDI).
- **Minor** · Graphics: 23 image(s) are larger than 1024 px (the 3DS GPU's texture limit) and must be drawn in tiles. Largest: Graphics/Battlebacks1/ヴィクトリア.png (1567×928).
- **Info** · Fonts: Changes the default font; the font file must be bundled. *(in Font)*
- **Info** · Fonts: Bundles 3 font(s): lolita.ttf, VL-Gothic-Regular.ttf, VL-PGothic-Regular.ttf.
- **Info** · Native code: Ships steam_api.dll, but no script calls it by name (may be loaded indirectly, or unused).

### Largest custom scripts

| # | Section | Lines |
|---:|---|---:|
| 114 | A1共通スクリプト | 1,094 |
| 132 | 戦闘コマンドカスタム1.05 | 952 |
| 121 | アイテム合成 | 889 |
| 156 | ネームウィンドウ | 765 |
| 145 | シンボル | 680 |
| 135 | 敵のHP表示 | 631 |
| 137 | 敵の行動賢く | 608 |
| 110 | 入手インフォ | 604 |
| 146 | 自動蘇生 | 555 |
| 164 | steam_acheivement | 420 |
| 125 | 62 ステート　ターンフレーム | 362 |
| 148 | リージョン通行 | 340 |
| 151 | hulogu | 339 |
| 160 | レベル限界突破 | 339 |
| 134 | 61 敵ＡＰゲージ描画 | 298 |

## BLACK SOULS II full ver.

`C:\Users\19196\Desktop\misc\Translate\New folder\Rpgmaker games\BLACK SOULS II`

**Verdict:** Possible, once the runtime supports the major items below

| | |
|---|---|
| Data | Packed in Game.rgss3a (2,591 files) |
| Screen | 640×480 (Graphics.resize_screen in "EX WINDOW"); 50% scale on the 400×240 top screen |
| Scripts | 224 sections; 114 custom (30,445 lines) |
| Script packs ($imported) | A1_AudioFadeIn, A1_Common_Script, A1_EventPath, A1_Name_Window, cyanic-SteamUserStatsLite, ShowEnemyStatus |
| Images | 2,569 (743.5 MB on disk, 2.60 GB if all decoded) |
| Audio | 674 OGG, 86 WAV, 0 MIDI, 123 other (1.07 GB) |
| Maps / movies / fonts | 410 / 1 / 2 |
| Total size | 2.58 GB |

### Findings

- **Major** · Video: Plays movies (Graphics.play_movie); needs an Ogg Theora decoder on 3DS. *(in A1共通スクリプト)*
- **Major** · Ruby: 30,445 lines of custom scripts. More code means more chances of hitting something the runtime lacks; scripts should be precompiled to bytecode during conversion.
- **Major** · Video: 1 movie file(s) (.ogv) need a Theora decoder.
- **Minor** · Ruby: Evaluates Ruby code from strings at runtime, so the compiler must ship on the 3DS. *(in 修正パッチ, スキル忘れ, 71 Game_Battler フレーム更新, 戦闘終了時戦闘不能解除, 戦闘開始時ステート, 特定スキル無効)*
- **Minor** · Ruby: Uses Fibers (mruby has them via a gem). *(in BGMフェードイン, アイテム預かり, メッセージスキップ)*
- **Minor** · Files: Reads/writes files directly; paths must map to RomFS/SD card. *(in A1共通スクリプト)*
- **Minor** · Graphics: Captures the screen (snap_to_bitmap); supported but slow on 3DS. *(in 燻りの森, ノイズ)*
- **Minor** · Graphics: Uses Bitmap blur effects, which are very slow on the 3DS CPU. *(in 燻りの森)*
- **Minor** · Native code: Steam integration (24 Win32API calls into steam_api); stub out, achievements don't exist on 3DS. *(in steam_acheivement)*
- **Minor** · Display: Runs at 640×480 (default is 544×416). On the 400×240 top screen that's 50% scale.
- **Minor** · Size: The game is 2,639 MB, so installs are slow. Re-encoding audio would shrink it.
- **Minor** · Audio: 123 audio file(s) in unusual formats (not OGG/WAV/MIDI).
- **Minor** · Graphics: 304 image(s) are larger than 1024 px (the 3DS GPU's texture limit) and must be drawn in tiles. Largest: Graphics/Characters/!$ダゴン.png (2100×2300).
- **Info** · Fonts: Bundles 2 font(s): VL-Gothic-Regular.ttf, VL-PGothic-Regular.ttf.
- **Info** · Native code: Ships steam_api.dll, but no script calls it by name (may be loaded indirectly, or unused).

### Largest custom scripts

| # | Section | Lines |
|---:|---|---:|
| 202 | アイテム預かり | 1,314 |
| 137 | 武器合成 | 1,184 |
| 111 | A1共通スクリプト | 1,094 |
| 155 | 戦闘コマンドカスタム1.05 | 952 |
| 169 | シンボル | 914 |
| 201 | ネームウィンドウ | 897 |
| 206 | 誓約データベース | 774 |
| 174 | 篝火移動 | 700 |
| 200 | 詳細ステータス | 685 |
| 207 | 誓約パートナー変更 | 679 |
| 159 | 敵のHP表示 | 631 |
| 140 | ダメポプ | 619 |
| 190 | 戦闘開始時ステート | 615 |
| 117 | 入手インフォ | 604 |
| 144 | ターン消費無し | 588 |

## B.0.10.4.1

`C:\Users\19196\Desktop\misc\Translate\New folder\Rpgmaker games\LonaRPG`

**Verdict:** Possible, once the runtime supports the major items below

| | |
|---|---|
| Data | Loose files |
| Screen | 640×360 (Graphics.resize_screen in "Data/Scripts/60_FullScreenPlus.rb"); 62% scale on the 400×240 top screen |
| Scripts | 1 sections + 1,254 .rb files loaded from disk; 1,255 custom (197,642 lines) |
| Script packs ($imported) | YEA-ClassSystem, YEA-MessageSystem |
| Images | 8,674 (265.5 MB on disk, 5.54 GB if all decoded) |
| Audio | 884 OGG, 0 WAV, 0 MIDI, 10 other (347.5 MB) |
| Maps / movies / fonts | 210 / 0 / 8 |
| Total size | 745.6 MB |

### Findings

- **Major** · Ruby: Loads 1,254 Ruby file(s) from disk at runtime instead of keeping them in Scripts.rvdata2. The converter must find and precompile them, or the runtime must ship the Ruby compiler.
- **Major** · Ruby: Uses threads (Thread.new). mruby has no threads, so this code needs rewriting or a cooperative shim. *(in Data/Scripts/Editables/120_Scene_MapTitle.rb)*
- **Major** · Native code: Uses DL/Fiddle to call native code directly. *(in Data/Scripts/Frames/RVscript/1000_Hime_AllKey.rb)*
- **Major** · Ruby: Loads external Ruby files or libraries (require). *(in Data/Scripts/Frames/RVscript/231_FileTool.rb)*
- **Major** · Video: Plays movies (Graphics.play_movie); needs an Ogg Theora decoder on 3DS. *(in Data/Scripts/Frames/40_Game_Interpreter.rb)*
- **Major** · Native code: 13 Win32API call(s) build the DLL/function name at runtime, so they can't be checked here. *(in Data/Scripts/Frames/RVscript/450_KHAS_LightGraphicLib.rb, ModScripts/2_LonaBitmapChanger.rb)*
- **Major** · Native code: Raw memory access; must be replaced with Ruby code: kernel32!RtlMoveMemory, kernel32!GlobalAlloc, kernel32!GlobalLock, kernel32!GlobalUnlock *(in Data/Scripts/Frames/RVscript/230_BitmapExport.rb, Data/Scripts/Frames/RVscript/520_Console.rb)*
- **Major** · Native code: Unrecognised Windows call; needs investigating: user32!MapVirtualKeyEx, user32!ToUnicodeEx, user32!SetKeyboardState, user32!OpenClipboard, user32!CloseClipboard, user32!EmptyClipboard, user32!GetClipboardData, user32!SetClipboardData *(in Data/Scripts/Frames/RVscript/1000_Hime_AllKey.rb, Data/Scripts/Frames/RVscript/520_Console.rb)*
- **Major** · Ruby: 197,642 lines of custom scripts. More code means more chances of hitting something the runtime lacks; scripts should be precompiled to bytecode during conversion.
- **Minor** · Native code: Gamepad input; map to 3DS buttons: xinput1_3!XInputSetState, xinput9_1_0!XInputSetState, xinput1_3!XInputGetState, xinput9_1_0!XInputGetState *(in Data/Scripts/Frames/RVscript/2000_GamePad.rb)*
- **Minor** · Native code: Mouse-wheel helper DLL; stub out or map to buttons: lonamousewheel!get_mouse_wheel *(in Data/Scripts/Frames/RVscript/4000_Mouse_Support.rb)*
- **Minor** · Display: Runs at 640×360 (default is 544×416). On the 400×240 top screen that's 62% scale.
- **Minor** · Audio: 10 audio file(s) in unusual formats (not OGG/WAV/MIDI).
- **Minor** · Graphics: 225 image(s) are larger than 1024 px (the 3DS GPU's texture limit) and must be drawn in tiles. Largest: Graphics/Characters/!FOREST/r8_25_Swamp2_WOOD_5.png (2720×2656).
- **Minor** · Graphics: 2 image(s) have damaged or unknown headers (e.g. Graphics/Portrait/Lona/chcg4_subpose2_MelaninMNipple.png). If they fail on PC too they're harmless; if the game decrypts them itself, the runtime must as well.
- **Minor** · Native code: Text conversion; emulate: kernel32!lstrlenA, kernel32!lstrcpyA *(in Data/Scripts/Frames/RVscript/520_Console.rb)*
- **Minor** · Native code: Keyboard state; map to 3DS buttons: user32!GetKeyboardState, user32!GetKeyboardLayout, user32!GetAsyncKeyState, user32!GetKeyState *(in Data/Scripts/Frames/RVscript/1000_Hime_AllKey.rb, Data/Scripts/Frames/RVscript/520_Console.rb)*
- **Minor** · Native code: GDI window painting (fullscreen borders etc.); no-op on 3DS: gdi32!CreateSolidBrush, gdi32!DeleteObject *(in Data/Scripts/60_FullScreenPlus.rb)*
- **Minor** · Native code: Simulated input/messages (often a fullscreen toggle); no-op: user32!SendInput *(in Data/Scripts/60_FullScreenPlus.rb)*
- **Minor** · Ruby: Evaluates Ruby code from strings at runtime, so the compiler must ship on the 3DS. *(in LoadUp, Data/HCGframes/Command_bath.rb, Data/HCGframes/event/NFL_OrkCamp2_DryCropse.rb, Data/Scripts/102_ScriptImport.rb, Data/Scripts/Editables/121_Scene_MapCredits.rb, Data/Scripts/Editables/29_Functions_417_Interpreter.rb, +22 more)*
- **Minor** · Ruby: Uses Fibers (mruby has them via a gem). *(in Data/Scripts/Editables/34_Functions_ChangeMap.rb, Data/Scripts/Frames/201_Galv's Cam Control 1.4.rb, Data/Scripts/Frames/202_pathfinding.rb, Data/Scripts/Frames/230_Ace_Message_System.rb, Data/Scripts/Frames/40_Game_Interpreter.rb, Data/Scripts/Frames/83_Window_Message.rb)*
- **Minor** · Ruby: Uses Zlib; the runtime needs a zlib binding. *(in Data/Scripts/Frames/RVscript/230_BitmapExport.rb)*
- **Minor** · Graphics: Captures the screen (snap_to_bitmap); supported but slow on 3DS. *(in Data/Scripts/Frames/6_SceneManager.rb)*
- **Minor** · Files: Reads/writes files directly; paths must map to RomFS/SD card. *(in LoadUp, Data/Scripts/0_removeF1F12.rb, Data/Scripts/102_ScriptImport.rb, Data/Scripts/103_FileGetter.rb, Data/Scripts/150_check_OSVER.rb, Data/Scripts/40_INI_loader.rb, +23 more)*
- **Minor** · Input: Has mouse-support code; the touchscreen could stand in. *(in Data/HCGframes/event/NoerEastCp_C130Enter.rb, Data/HCGframes/event/SMRefugeeCamp_EnterCBT.rb, Data/HCGframes/event/SouthFL_Warfare_C130Enter.rb, Data/Scripts/Editables/120_Scene_MapTitle.rb, Data/Scripts/Editables/122_Scene_TitleOption.rb, Data/Scripts/Editables/123_Scene_FirstTimeSetup.rb, +22 more)*
- **Minor** · Native code: Helper DLL that blocks PC hotkeys (F1/F12/Alt+Enter); no-op on 3DS: f1altenterf12!hook *(in Data/Scripts/0_removeF1F12.rb)*
- **Minor** · Native code: Window management or painting (fullscreen/resize helpers); no-op on 3DS: user32!CreateWindowEx, user32!GetClientRect, user32!GetDC, user32!GetSystemMetrics, user32!GetWindowRect, user32!FillRect, user32!FindWindow, user32!ReleaseDC, user32!SetWindowLong, user32!SetWindowPos, user32!ShowWindow, user32!SystemParametersInfo, user32!UpdateWindow *(in Data/Scripts/60_FullScreenPlus.rb)*
- **Minor** · Graphics: Uses Bitmap blur effects, which are very slow on the 3DS CPU. *(in Data/Scripts/Frames/6_SceneManager.rb)*
- **Info** · Fonts: Changes the default font; the font file must be bundled. *(in Data/Scripts/300_FinalStep.rb)*
- **Info** · Native code: Ships msvcr120.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Fonts: Bundles 8 font(s): DenkOne-Regular.ttf, KaushanScript-Regular.otf, SYS-CHT-NotoSansCJKtc-Medium.otf, SYS-DEFAULT-NotoSansCJKtc-Black.otf, SYS-KOR-sourcehansans-bold.otf, SYS-UKR-Noto Sans LRPG Black.ttf, VL-Gothic-Regular.ttf, VL-PGothic-Regular.ttf.
- **Info** · Native code: Ships msvcp140.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Native code: Ships msvcr120.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Native code: Ships MouseWheeOLD.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Native code: Ships BitmapChanger_Optimization.dll, but no script calls it by name (may be loaded indirectly, or unused).

### Largest custom scripts

| # | Section | Lines |
|---:|---|---:|
| -1 | Data/Scripts/Editables/500_animation.rb | 3,711 |
| -1 | Data/Scripts/Editables/509_SoundsLibs.rb | 3,569 |
| -1 | Data/Scripts/Frames/39_Game_Event.rb | 2,262 |
| -1 | Data/Scripts/Frames/RVscript/460_KHAS_LightLib.rb | 2,077 |
| -1 | Data/Scripts/Editables/34_Functions_RegionMap.rb | 1,883 |
| -1 | Data/Scripts/Editables/480_EventCharacterBatch.rb | 1,821 |
| -1 | Data/Scripts/Frames/203_Storage Boxes.rb | 1,818 |
| -1 | Data/Scripts/Frames/25_Game_Actor.rb | 1,775 |
| -1 | Data/Scripts/Frames/RVscript/231_FileTool.rb | 1,639 |
| -1 | Data/Scripts/Frames/281_Game_NonPlayerCharacter.rb | 1,597 |
| -1 | Data/Scripts/Frames/40_Game_Interpreter.rb | 1,527 |
| -1 | Data/Scripts/Frames/31_Game_Map.rb | 1,422 |
| -1 | Data/Scripts/Frames/35_Game_Player.rb | 1,385 |
| -1 | Data/Scripts/Editables/28_Functions_Chcg_Events.rb | 1,347 |
| -1 | Data/Scripts/Frames/5_DataManager.rb | 1,206 |

## Princess & Conquest

`C:\Users\19196\Desktop\misc\Translate\New folder\Rpgmaker games\[Kimochi] PnC v1.05 - Copy`

**Verdict:** Possible, once the runtime supports the major items below

| | |
|---|---|
| Data | Packed in Game.rgss3a (58,715 files) |
| Screen | 800×608 (Graphics.resize_screen in "res"); 39% scale on the 400×240 top screen |
| Scripts | 185 sections; 59 custom (43,087 lines) |
| Script packs ($imported) | ATS_SpecialMessageCodes, cyanic-SteamUserStatsLite, Emerald, KRX-AlchemicSynthesis, KRX-GrathnodeInstall, MA_CompositeGraphics, MA_ExtraMovementFrames, MA_FixPictureToMap, MA_IconHorzCommand_1, MA_InsertCommand, MA_ParagraphFormat_1, MA_QuestJournal_1, mog_battle_camera, mog_weather_ex, req, TH_AreaOverlay, TH_ItemRarity, TH_MapSaver, TH_MessageSkip, TH_OverlayPassageMap, TH_RegionOverlay, ve_anti_lag, ve_basic_module, Vlue_SleekPopup, YEA-AceEquipEngine, YEA-AceMenuEngine, YEA-BattleEngine, YEA-ClassSystem, YEA-CoreEngine, YEA-EquipDynamicStats, YEA-ItemMenu, YEA-JPManager, YEA-MessageSystem, YEA-ParallaxLock, YEA-PartySystem, YEA-SaveEngine, YEA-StopAllMovement, YEA-SystemOptions, YSA-SlotBattle, YSE-BasicModule (+8 more) |
| Images | 58,542 (968.8 MB on disk, 23.29 GB if all decoded) |
| Audio | 624 OGG, 20 WAV, 0 MIDI, 24 other (321.4 MB) |
| Maps / movies / fonts | 541 / 0 / 10 |
| Total size | 2.25 GB |

### Findings

- **Major** · Native code: Uses DL/Fiddle to call native code directly. *(in Screenshot Map)*
- **Major** · Display: Runs at 800×608 (default is 544×416). On the 400×240 top screen that's 39% scale.
- **Major** · Ruby: 43,087 lines of custom scripts. More code means more chances of hitting something the runtime lacks; scripts should be precompiled to bytecode during conversion.
- **Minor** · Graphics: 618 image(s) are larger than 1024 px (the 3DS GPU's texture limit) and must be drawn in tiles. Largest: Graphics/Parallaxes/Cave of Giants lava.png (2880×3840).
- **Minor** · Audio: 24 audio file(s) in unusual formats (not OGG/WAV/MIDI).
- **Minor** · Size: The game is 2,307 MB, so installs are slow. Re-encoding audio would shrink it.
- **Minor** · Native code: Gamepad input; map to 3DS buttons: xinput9_1_0!XInputSetState, xinput9_1_0!XInputGetState *(in Controller)*
- **Minor** · Native code: GDI window painting (fullscreen borders etc.); no-op on 3DS: gdi32!CreateSolidBrush, gdi32!DeleteObject *(in fscreen)*
- **Minor** · Native code: INI file access; emulate: kernel32!GetPrivateProfileString, kernel32!WritePrivateProfileString *(in fscreen)*
- **Minor** · Native code: Window management or painting (fullscreen/resize helpers); no-op on 3DS: user32!CreateWindowEx, user32!GetClientRect, user32!GetDC, user32!GetSystemMetrics, user32!GetWindowRect, user32!FillRect, user32!FindWindow, user32!ReleaseDC, user32!SetWindowLong, user32!SetWindowPos, user32!ShowWindow, user32!SystemParametersInfo, user32!UpdateWindow *(in fscreen)*
- **Minor** · Native code: Message box; show as an on-screen dialog: user32!MessageBox *(in Yami Core)*
- **Minor** · Native code: Simulated input/messages (often a fullscreen toggle); no-op: user32!SendInput *(in fscreen)*
- **Minor** · Native code: File system; map to the SD card: kernel32!GetModuleFileNameA *(in ModManagerLoader)*
- **Minor** · Native code: Steam integration (26 Win32API calls into steam_api); stub out, achievements don't exist on 3DS. *(in Steam)*
- **Minor** · Input: Has mouse-support code; the touchscreen could stand in. *(in ISPDS, Quests)*
- **Minor** · Graphics: Uses Bitmap blur effects, which are very slow on the 3DS CPU. *(in Map Effects)*
- **Minor** · Ruby: Uses Zlib; the runtime needs a zlib binding. *(in Yami Core)*
- **Minor** · Files: Reads/writes files directly; paths must map to RomFS/SD card. *(in ModManagerLoader, SAS IV — Enemy HP Bars, Screenshot Map, Yami Core, patch sys, patch sys2, +4 more)*
- **Minor** · Ruby: Uses Fibers (mruby has them via a gem). *(in msg skip, Quests)*
- **Minor** · Ruby: Evaluates Ruby code from strings at runtime, so the compiler must ship on the 3DS. *(in Sapphire Action System IV, ISPDS, victor, patch sys, patch sys2, patch sys3, +2 more)*
- **Minor** · Native code: UUID generation; emulate: rpcrt4!UuidFromString *(in Screenshot Map)*
- **Info** · Native code: Ships screenshot.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Fonts: Changes the default font; the font file must be bundled. *(in Pre Title)*
- **Info** · Fonts: Bundles 10 font(s): 04b19.ttf, BebasNeueBold.otf, CCComicrazy Roman.ttf, foo.ttf, manaspc.ttf, MODERNESANS.ttf, pornsa.ttf, TG.TTF, VL-Gothic-Regular.ttf, VL-PGothic-Regular.ttf.
- **Info** · Native code: Ships CoGenDrm.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Native code: Ships RPGVXAceENU.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Native code: Ships SciLexer.dll, but no script calls it by name (may be loaded indirectly, or unused).
- **Info** · Native code: Ships steam_api.dll, but no script calls it by name (may be loaded indirectly, or unused).

### Largest custom scripts

| # | Section | Lines |
|---:|---|---:|
| 158 | Quests | 5,686 |
| 124 | Sapphire Action System IV | 5,420 |
| 133 | ISPDS | 4,113 |
| 132 | ISPDS Core | 1,797 |
| 134 | victor | 1,647 |
| 122 | Yanfly equip | 1,428 |
| 149 | p sys | 1,286 |
| 175 | MOG_Weather_EX | 1,221 |
| 169 | Ace Item | 1,160 |
| 123 | armor sets | 1,150 |
| 168 | Yanfly Sys Opt | 1,069 |
| 138 | Screenshot Map | 1,060 |
| 129 | SAS IV - Damage Sprites | 1,036 |
| 139 | Autosave | 963 |
| 141 | KALE | 939 |

