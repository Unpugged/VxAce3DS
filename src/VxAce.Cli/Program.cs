using System.Text;
using RpgCiaBuilder.Core.Build;
using VxAce.Core.Analysis;
using VxAce.Core.Game;

namespace VxAce.Cli;

internal static class Program
{
    private const string Usage = """
        Usage:
          vxace analyze <game-or-folder-of-games>... [--out report.md]
              Compatibility report: what a 3DS runtime needs for the game(s). Reads only.
          vxace scripts <game> [--show <n>]
              List the script sections (load order, lines, default/custom), or print section n.
          vxace extract <game> <output-folder>
              Unpack Game.rgss3a and write every script section as a numbered .rb file.
        """;

    private static int Main(string[] args)
    {
        Console.OutputEncoding = Encoding.UTF8;
        if (args.Length < 2 || args[0] is "-h" or "--help")
        {
            Console.WriteLine(Usage);
            return args.Length == 0 ? 1 : 0;
        }

        try
        {
            return args[0] switch
            {
                "analyze" => Analyze(PositionalArgs(args, "--out"), OptionValue(args, "--out")),
                "scripts" => ListScripts(args[1], OptionValue(args, "--show")),
                "extract" when args.Length >= 3 => Extract(args[1], args[2]),
                _ => Fail("Unknown command or missing arguments.\n\n" + Usage),
            };
        }
        catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException)
        {
            return Fail(ex.Message);
        }
    }

    private static int Analyze(IReadOnlyList<string> paths, string? outFile)
    {
        var roots = paths.SelectMany(FindGames).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        if (roots.Count == 0) return Fail($"No VX Ace games found in {string.Join(", ", paths)}.");

        var reports = new List<CompatibilityReport>();
        foreach (var root in roots)
        {
            Console.Error.Write($"Analysing {Path.GetFileName(root)}… ");
            try
            {
                using var game = VxAceGame.Open(root);
                var report = CompatibilityAnalyzer.Analyze(game);
                reports.Add(report);
                Console.Error.WriteLine(report.Verdict);
            }
            catch (InvalidDataException ex)
            {
                Console.Error.WriteLine($"failed: {ex.Message}");
            }
        }

        var markdown = ReportWriter.Markdown(reports);
        if (outFile is not null)
        {
            File.WriteAllText(outFile, markdown, new UTF8Encoding(false));
            Console.Error.WriteLine($"Report written to {Path.GetFullPath(outFile)}");
        }
        else
        {
            Console.WriteLine(markdown);
        }
        return 0;
    }

    /// <summary>The path itself if it's a game, else every game folder found up to two levels below it.</summary>
    private static List<string> FindGames(string path)
    {
        var full = Path.GetFullPath(path);
        if (VxAceGame.LooksLikeVxAce(full)) return [full];
        if (!Directory.Exists(full)) throw new DirectoryNotFoundException($"Folder not found: {full}");

        var options = new EnumerationOptions { IgnoreInaccessible = true };
        var found = new List<string>();
        foreach (var dir in Directory.EnumerateDirectories(full, "*", options).OrderBy(d => d, StringComparer.OrdinalIgnoreCase))
        {
            if (VxAceGame.LooksLikeVxAce(dir)) found.Add(dir);
            else found.AddRange(Directory.EnumerateDirectories(dir, "*", options).Where(VxAceGame.LooksLikeVxAce));
        }
        return found;
    }

    private static int ListScripts(string path, string? show)
    {
        using var game = VxAceGame.Open(path);
        var sections = ScriptsFile.Parse(game.ReadFile(ScriptsFile.PathInGame));
        if (show is not null)
        {
            if (!int.TryParse(show, out int index) || index < 0 || index >= sections.Count)
                return Fail($"--show needs a section number between 0 and {sections.Count - 1}.");
            Console.WriteLine(sections[index].Code);
            return 0;
        }
        foreach (var s in sections)
        {
            bool custom = s.Code.Trim().Length > 0 && !ScriptsFile.DefaultSectionNames.Contains(s.Name.Trim());
            Console.WriteLine($"{s.Index,4}  {(custom ? "custom " : s.Code.Trim().Length == 0 ? "(empty)" : "default")}  {s.LineCount,6}  {s.Name}");
        }
        return 0;
    }

    private static int Extract(string path, string output)
    {
        using var game = VxAceGame.Open(path);
        Directory.CreateDirectory(output);

        int files = 0;
        if (game.Archive is { } archive)
        {
            foreach (var entry in archive.Entries)
            {
                var target = Path.Combine(output, entry.Name.Replace('/', Path.DirectorySeparatorChar));
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                File.WriteAllBytes(target, archive.Read(entry));
                files++;
            }
        }

        var scriptsDir = Path.Combine(output, "Scripts");
        Directory.CreateDirectory(scriptsDir);
        var sections = ScriptsFile.Parse(game.ReadFile(ScriptsFile.PathInGame));
        foreach (var s in sections.Where(s => s.Code.Length > 0))
        {
            var name = CiaProject.SafeFileName(string.IsNullOrWhiteSpace(s.Name) ? "untitled" : s.Name.Trim());
            File.WriteAllText(Path.Combine(scriptsDir, $"{s.Index:D3} {name}.rb"), s.Code, new UTF8Encoding(false));
        }

        Console.WriteLine($"Extracted {files} archive files and {sections.Count(s => s.Code.Length > 0)} scripts to {Path.GetFullPath(output)}");
        return 0;
    }

    /// <summary>Arguments after the command that aren't options or option values.</summary>
    private static List<string> PositionalArgs(string[] args, params string[] optionsWithValues)
    {
        var result = new List<string>();
        for (int i = 1; i < args.Length; i++)
        {
            if (optionsWithValues.Contains(args[i])) { i++; continue; }
            result.Add(args[i]);
        }
        return result;
    }

    private static string? OptionValue(string[] args, string name)
    {
        int i = Array.IndexOf(args, name);
        return i >= 0 && i + 1 < args.Length ? args[i + 1] : null;
    }

    private static int Fail(string message)
    {
        Console.Error.WriteLine(message);
        return 1;
    }
}
