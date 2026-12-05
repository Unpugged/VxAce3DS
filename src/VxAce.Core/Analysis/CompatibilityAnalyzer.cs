using System.Text.RegularExpressions;
using RpgCiaBuilder.Core.Imaging;
using VxAce.Core.Game;

namespace VxAce.Core.Analysis;

/// <summary>
/// Works out what a 3DS runtime would need for a VX Ace game: script features, native (Win32API)
/// calls, screen size, and asset formats/sizes. It reads only; nothing in the game folder changes.
/// </summary>
public static partial class CompatibilityAnalyzer
{
    private sealed record FeatureRule(Regex Pattern, Severity Severity, string Area, string Message);

    // Patterns run over every script section; a hit records the section name.
    private static readonly FeatureRule[] Rules =
    [
        new(new Regex(@"\bThread\.(?:new|start)\b"), Severity.Major, "Ruby",
            "Uses threads (Thread.new). mruby has no threads, so this code needs rewriting or a cooperative shim."),
        new(new Regex(@"\b(?:DL|Fiddle)::"), Severity.Major, "Native code",
            "Uses DL/Fiddle to call native code directly."),
        new(new Regex(@"\bWIN32OLE\b"), Severity.Major, "Native code",
            "Uses WIN32OLE (Windows COM automation)."),
        new(new Regex(@"\b(?:TCPSocket|UDPSocket|Socket\.new|Net::HTTP)\b"), Severity.Major, "Networking",
            "Uses network sockets."),
        new(new Regex(@"(?<![\w.])require\s*\(?\s*['""]"), Severity.Major, "Ruby",
            "Loads external Ruby files or libraries (require)."),
        new(new Regex(@"\bGraphics\.play_movie\b"), Severity.Major, "Video",
            "Plays movies (Graphics.play_movie); needs an Ogg Theora decoder on 3DS."),
        new(new Regex(@"\bObjectSpace\b"), Severity.Minor, "Ruby",
            "Uses ObjectSpace; needs emulation."),
        // eval of a string literal, heredoc or variable (but not instance_eval { block }, which needs no compiler)
        new(new Regex(@"(?<![\w.])(?:eval|instance_eval|class_eval|module_eval)\s*\(?\s*(?:[""'%]|<<|[a-z_]\w*\s*(?:\)|,|$))",
                RegexOptions.Multiline), Severity.Minor, "Ruby",
            "Evaluates Ruby code from strings at runtime, so the compiler must ship on the 3DS."),
        new(new Regex(@"\bFiber\b"), Severity.Minor, "Ruby",
            "Uses Fibers (mruby has them via a gem)."),
        new(new Regex(@"\b(?:File|Dir|FileTest|IO)\.(?!basename|extname|dirname|join|expand_path)\w+"), Severity.Minor, "Files",
            "Reads/writes files directly; paths must map to RomFS/SD card."),
        new(new Regex(@"\bZlib::"), Severity.Minor, "Ruby",
            "Uses Zlib; the runtime needs a zlib binding."),
        new(new Regex(@"\bGraphics\.snap_to_bitmap\b"), Severity.Minor, "Graphics",
            "Captures the screen (snap_to_bitmap); supported but slow on 3DS."),
        new(new Regex(@"\.(?:blur|radial_blur)\b"), Severity.Minor, "Graphics",
            "Uses Bitmap blur effects, which are very slow on the 3DS CPU."),
        new(new Regex(@"\bFont\.default_name\s*="), Severity.Info, "Fonts",
            "Changes the default font; the font file must be bundled."),
        new(new Regex(@"\bMouse\b"), Severity.Minor, "Input",
            "Has mouse-support code; the touchscreen could stand in."),
    ];

    [GeneratedRegex(@"Win32API\.new\s*\(\s*(['""])([^'""]+)\1\s*,\s*(['""])([^'""]+)\3")]
    private static partial Regex Win32ApiLiteral();

    [GeneratedRegex(@"Win32API\.new\s*\(")]
    private static partial Regex Win32ApiAny();

    [GeneratedRegex(@"\bGraphics\.resize_screen\s*\(?\s*(\d+)\s*,\s*(\d+)")]
    private static partial Regex ResizeScreen();

    [GeneratedRegex(@"\$imported\s*\[\s*:?[""']?([A-Za-z][A-Za-z0-9_\-]*)")]
    private static partial Regex ImportedKey();

    public static CompatibilityReport Analyze(VxAceGame game)
    {
        var report = new CompatibilityReport
        {
            Root = game.Root,
            Title = string.IsNullOrWhiteSpace(game.Title) ? Path.GetFileName(game.Root) : game.Title,
            Packed = game.IsPacked,
            ArchiveFiles = game.Archive?.Entries.Count ?? 0,
        };

        var bundledDlls = Directory.EnumerateFiles(game.Root, "*.dll", SearchOption.AllDirectories)
            .Select(Path.GetFileName)
            .Where(n => n is not null && !NativeCallCatalog.IsEngineDll(n))
            .Select(n => n!)
            .ToList();
        report.BundledDlls.AddRange(bundledDlls);

        AnalyzeScripts(game, report, bundledDlls);
        AnalyzeAssets(game, report);
        AddGeneralFindings(report);

        report.Findings.Sort((a, b) => a.Severity.CompareTo(b.Severity));
        return report;
    }

    private static void AnalyzeScripts(VxAceGame game, CompatibilityReport report, List<string> bundledDlls)
    {
        if (game.Find(ScriptsFile.PathInGame) is null)
        {
            report.Findings.Add(new(Severity.Blocker, "Scripts", "No Data/Scripts.rvdata2 found.", []));
            return;
        }

        IReadOnlyList<ScriptSection> sections;
        try
        {
            sections = ScriptsFile.Parse(game.ReadFile(ScriptsFile.PathInGame));
        }
        catch (InvalidDataException ex)
        {
            report.Findings.Add(new(Severity.Blocker, "Scripts", $"Couldn't read Scripts.rvdata2: {ex.Message}", []));
            return;
        }

        // Script sources: the editor's sections, plus .rb files some games (e.g. LonaRPG) load from disk at runtime.
        var sources = new List<(string Label, string Code, bool Custom)>();
        foreach (var s in sections)
        {
            bool custom = s.Code.Trim().Length > 0 && !ScriptsFile.DefaultSectionNames.Contains(s.Name.Trim());
            report.Scripts.Add(new ScriptSummary(s.Index, s.Name, s.LineCount, custom));
            if (s.Code.Length > 0)
                sources.Add((string.IsNullOrWhiteSpace(s.Name) ? $"#{s.Index}" : s.Name.Trim(), s.Code, custom));
        }

        var externalFiles = game.Files.Where(f => f.Path.EndsWith(".rb", StringComparison.OrdinalIgnoreCase))
            .OrderBy(f => f.Path, StringComparer.OrdinalIgnoreCase).ToList();
        foreach (var file in externalFiles)
        {
            string code;
            try { code = System.Text.Encoding.UTF8.GetString(game.ReadFile(file.Path)); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { continue; }
            var summary = new ScriptSummary(-1, file.Path, code.Length == 0 ? 0 : code.Count(c => c == '\n') + 1, IsCustom: true);
            report.Scripts.Add(summary);
            sources.Add((file.Path, code, true));
        }
        report.ExternalScriptFiles = externalFiles.Count;
        if (externalFiles.Count > 0)
            report.Findings.Add(new(Severity.Major, "Ruby",
                $"Loads {externalFiles.Count:N0} Ruby file(s) from disk at runtime instead of keeping them in Scripts.rvdata2. " +
                "The converter must find and precompile them, or the runtime must ship the Ruby compiler.", []));

        var ruleHits = Rules.ToDictionary(r => r, _ => new List<string>());
        var packs = new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
        var dynamicNative = new Dictionary<string, int>(StringComparer.Ordinal);

        foreach (var (label, rawCode, custom) in sources)
        {
            var code = StripComments(rawCode);

            // RPG Maker's own sections use play_movie, Fibers, files, blur etc. by design; those are baseline
            // runtime requirements, not findings, so feature rules only look at the game's own code.
            if (custom)
                foreach (var rule in Rules)
                    if (rule.Pattern.IsMatch(code)) ruleHits[rule].Add(label);

            foreach (Match m in ResizeScreen().Matches(code))
            {
                report.Width = int.Parse(m.Groups[1].Value);
                report.Height = int.Parse(m.Groups[2].Value);
                report.ResolutionSource = $"Graphics.resize_screen in \"{label}\"";
            }

            foreach (Match m in ImportedKey().Matches(code))
                packs.Add(m.Groups[1].Value);

            int literal = 0;
            foreach (Match m in Win32ApiLiteral().Matches(code))
            {
                literal++;
                var dll = NativeCallCatalog.NormalizeDll(m.Groups[2].Value);
                var function = m.Groups[4].Value;
                bool shipped = bundledDlls.Any(b => NativeCallCatalog.NormalizeDll(b) == dll);
                var (severity, assessment) = NativeCallCatalog.Classify(dll, function, shipped);
                if (!report.NativeCalls.Any(c => c.Dll == dll && c.Function == function))
                    report.NativeCalls.Add(new NativeCall(dll, function, label, severity, assessment));
            }

            int any = Win32ApiAny().Matches(code).Count;
            if (any > literal) dynamicNative[label] = dynamicNative.GetValueOrDefault(label) + any - literal;
        }

        report.ScriptPacks.AddRange(packs);

        foreach (var (rule, scripts) in ruleHits)
            if (scripts.Count > 0) report.Findings.Add(new(rule.Severity, rule.Area, rule.Message, scripts.Distinct().ToList()));

        // Dynamic Win32API calls in Steam scripts are achievements/stats: harmless to stub out.
        bool IsSteam(string label) =>
            label.Contains("steam", StringComparison.OrdinalIgnoreCase) ||
            sources.Any(s => s.Label == label && s.Code.Contains("steam_api", StringComparison.OrdinalIgnoreCase));
        var steam = dynamicNative.Where(kv => IsSteam(kv.Key)).ToList();
        var other = dynamicNative.Where(kv => !IsSteam(kv.Key)).ToList();
        if (steam.Count > 0)
            report.Findings.Add(new(Severity.Minor, "Native code",
                $"Steam integration ({steam.Sum(kv => kv.Value)} Win32API calls into steam_api); stub out, achievements don't exist on 3DS.",
                steam.Select(kv => kv.Key).ToList()));
        if (other.Count > 0)
            report.Findings.Add(new(Severity.Major, "Native code",
                $"{other.Sum(kv => kv.Value)} Win32API call(s) build the DLL/function name at runtime, so they can't be checked here.",
                other.Select(kv => kv.Key).ToList()));

        foreach (var group in report.NativeCalls.GroupBy(c => (c.Severity, c.Assessment)))
        {
            var calls = string.Join(", ", group.Select(c => $"{c.Dll}!{c.Function}").Distinct());
            report.Findings.Add(new(group.Key.Severity, "Native code", $"{group.Key.Assessment}: {calls}",
                group.Select(c => c.Script).Distinct().ToList()));
        }

        int customLines = report.CustomLines;
        if (customLines > 20000)
            report.Findings.Add(new(Severity.Major, "Ruby",
                $"{customLines:N0} lines of custom scripts. More code means more chances of hitting something the runtime lacks; " +
                "scripts should be precompiled to bytecode during conversion.", []));
        else if (customLines > 5000)
            report.Findings.Add(new(Severity.Minor, "Ruby",
                $"{customLines:N0} lines of custom scripts; precompile to bytecode during conversion.", []));
    }

    /// <summary>Removes =begin/=end blocks and # line comments so commented-out code doesn't count.</summary>
    private static string StripComments(string code)
    {
        var lines = code.Split('\n');
        var kept = new List<string>(lines.Length);
        bool inBlock = false;
        foreach (var line in lines)
        {
            if (line.StartsWith("=begin")) { inBlock = true; continue; }
            if (line.StartsWith("=end")) { inBlock = false; continue; }
            if (inBlock) continue;
            var trimmed = line.TrimStart();
            if (trimmed.StartsWith('#')) continue;
            kept.Add(line);
        }
        return string.Join('\n', kept);
    }

    private static readonly HashSet<string> ImageExtensions = new(StringComparer.OrdinalIgnoreCase) { ".png", ".jpg", ".jpeg", ".bmp" };

    private static void AnalyzeAssets(VxAceGame game, CompatibilityReport report)
    {
        var a = report.Assets;
        foreach (var file in game.Files)
        {
            a.TotalBytes += file.Size;
            var ext = Path.GetExtension(file.Path);
            var top = file.Path.Split('/')[0];

            if (top.Equals("Graphics", StringComparison.OrdinalIgnoreCase) && ImageExtensions.Contains(ext))
            {
                a.Images++;
                a.ImageBytes += file.Size;
                byte[] header;
                try { header = game.ReadFile(file.Path, ImageInfo.HeaderBytes); }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { continue; }
                if (!ImageInfo.TryReadSize(header, out int w, out int h))
                {
                    if (!ext.Equals(".jpg", StringComparison.OrdinalIgnoreCase) && !ext.Equals(".jpeg", StringComparison.OrdinalIgnoreCase))
                    {
                        a.UnreadableImages++;
                        a.UnreadableExample ??= file.Path;
                    }
                    continue;
                }

                a.DecodedImageBytes += (long)w * h * 4;
                if (w > 1024 || h > 1024) a.ImagesOver1024++;
                if ((long)w * h > (long)a.LargestImageWidth * a.LargestImageHeight)
                {
                    a.LargestImage = file.Path;
                    a.LargestImageWidth = w;
                    a.LargestImageHeight = h;
                }
            }
            else if (top.Equals("Audio", StringComparison.OrdinalIgnoreCase))
            {
                a.AudioBytes += file.Size;
                switch (ext.ToLowerInvariant())
                {
                    case ".ogg": a.AudioOgg++; break;
                    case ".wav": a.AudioWav++; break;
                    case ".mid" or ".midi": a.AudioMidi++; break;
                    default: a.AudioOther++; break;
                }
            }
            else if (top.Equals("Movies", StringComparison.OrdinalIgnoreCase) && ext.Equals(".ogv", StringComparison.OrdinalIgnoreCase))
            {
                a.Movies++;
            }
            else if (top.Equals("Fonts", StringComparison.OrdinalIgnoreCase) && ext.ToLowerInvariant() is ".ttf" or ".otf" or ".ttc")
            {
                a.Fonts++;
                a.FontNames.Add(Path.GetFileName(file.Path));
            }
            else if (file.Path.StartsWith("Data/Map", StringComparison.OrdinalIgnoreCase)
                     && Regex.IsMatch(Path.GetFileName(file.Path), @"^Map\d{3}\.rvdata2$", RegexOptions.IgnoreCase))
            {
                a.Maps++;
            }
        }
    }

    private static void AddGeneralFindings(CompatibilityReport report)
    {
        var a = report.Assets;

        if (report.Width != 544 || report.Height != 416)
        {
            var sev = report.TopScreenScale < 0.5 ? Severity.Major : Severity.Minor;
            report.Findings.Add(new(sev, "Display",
                $"Runs at {report.Width}×{report.Height} (default is 544×416). On the 400×240 top screen that's " +
                $"{report.TopScreenScale:P0} scale.", []));
        }

        if (a.TotalBytes > 3_800L << 20)
            report.Findings.Add(new(Severity.Blocker, "Size",
                $"The game is {a.TotalBytes >> 20:N0} MB; CIAs are limited to 4 GB. Assets would need re-encoding.", []));
        else if (a.TotalBytes > 1L << 30)
            report.Findings.Add(new(Severity.Minor, "Size",
                $"The game is {a.TotalBytes >> 20:N0} MB, so installs are slow. Re-encoding audio would shrink it.", []));

        if (a.Movies > 0)
            report.Findings.Add(new(Severity.Major, "Video", $"{a.Movies} movie file(s) (.ogv) need a Theora decoder.", []));
        if (a.AudioMidi > 0)
            report.Findings.Add(new(Severity.Minor, "Audio",
                $"{a.AudioMidi} MIDI file(s) need a software synthesizer plus soundfont (CPU cost).", []));
        if (a.AudioOther > 0)
            report.Findings.Add(new(Severity.Minor, "Audio", $"{a.AudioOther} audio file(s) in unusual formats (not OGG/WAV/MIDI).", []));
        if (a.ImagesOver1024 > 0)
            report.Findings.Add(new(Severity.Minor, "Graphics",
                $"{a.ImagesOver1024} image(s) are larger than 1024 px (the 3DS GPU's texture limit) and must be drawn in tiles. " +
                $"Largest: {a.LargestImage} ({a.LargestImageWidth}×{a.LargestImageHeight}).", []));
        if (a.Fonts > 0)
            report.Findings.Add(new(Severity.Info, "Fonts", $"Bundles {a.Fonts} font(s): {string.Join(", ", a.FontNames)}.", []));
        if (a.UnreadableImages > 0)
            report.Findings.Add(new(Severity.Minor, "Graphics",
                $"{a.UnreadableImages:N0} image(s) have damaged or unknown headers (e.g. {a.UnreadableExample}). " +
                "If they fail on PC too they're harmless; if the game decrypts them itself, the runtime must as well.", []));

        foreach (var dll in report.BundledDlls.Where(d => !report.NativeCalls.Any(c =>
                     c.Dll == NativeCallCatalog.NormalizeDll(d))))
        {
            report.Findings.Add(new(Severity.Info, "Native code",
                $"Ships {dll}, but no script calls it by name (may be loaded indirectly, or unused).", []));
        }
    }
}
