using System.Text;
using RpgCiaBuilder.Core.Build;

namespace VxAce.Core.Analysis;

/// <summary>Writes compatibility reports as Markdown.</summary>
public static class ReportWriter
{
    public static string Markdown(IReadOnlyList<CompatibilityReport> reports)
    {
        var sb = new StringBuilder();
        sb.AppendLine("# VX Ace → 3DS compatibility report").AppendLine();

        if (reports.Count > 1)
        {
            sb.AppendLine("| Game | Verdict | Blockers | Major | Minor | Custom script lines | Size |");
            sb.AppendLine("|---|---|---:|---:|---:|---:|---:|");
            foreach (var r in reports)
                sb.AppendLine($"| {Escape(r.Title)} | {r.Verdict} | {r.Count(Severity.Blocker)} | {r.Count(Severity.Major)} | " +
                              $"{r.Count(Severity.Minor)} | {r.CustomLines:N0} | {CiaBuilder.FormatSize(r.Assets.TotalBytes)} |");
            sb.AppendLine();
            AppendRuntimeNeeds(sb, reports);
        }

        foreach (var r in reports) AppendGame(sb, r);
        return sb.ToString();
    }

    /// <summary>What the runtime must provide to cover every analysed game.</summary>
    private static void AppendRuntimeNeeds(StringBuilder sb, IReadOnlyList<CompatibilityReport> reports)
    {
        sb.AppendLine("## What the runtime needs for all of these").AppendLine();
        var needs = reports
            .SelectMany(r => r.Findings.Where(f => f.Severity is Severity.Major or Severity.Minor).Select(f => (r.Title, f)))
            .GroupBy(x => (x.f.Area, x.f.Severity))
            .OrderBy(g => g.Key.Severity).ThenBy(g => g.Key.Area);
        foreach (var g in needs)
            sb.AppendLine($"- **{g.Key.Severity} · {g.Key.Area}:** {string.Join("; ", g.Select(x => x.Title).Distinct())}");
        sb.AppendLine();
    }

    private static void AppendGame(StringBuilder sb, CompatibilityReport r)
    {
        var a = r.Assets;
        sb.AppendLine($"## {Escape(r.Title)}").AppendLine();
        sb.AppendLine($"`{r.Root}`").AppendLine();
        sb.AppendLine($"**Verdict:** {r.Verdict}").AppendLine();

        sb.AppendLine("| | |").AppendLine("|---|---|");
        sb.AppendLine($"| Data | {(r.Packed ? $"Packed in Game.rgss3a ({r.ArchiveFiles:N0} files)" : "Loose files")} |");
        sb.AppendLine($"| Screen | {r.Width}×{r.Height} ({r.ResolutionSource}); {r.TopScreenScale:P0} scale on the 400×240 top screen |");
        int sections = r.Scripts.Count - r.ExternalScriptFiles;
        sb.AppendLine($"| Scripts | {sections} sections" +
                      (r.ExternalScriptFiles > 0 ? $" + {r.ExternalScriptFiles:N0} .rb files loaded from disk" : "") +
                      $"; {r.CustomScriptCount:N0} custom ({r.CustomLines:N0} lines) |");
        if (r.ScriptPacks.Count > 0)
            sb.AppendLine($"| Script packs ($imported) | {Escape(string.Join(", ", r.ScriptPacks.Take(40)))}{(r.ScriptPacks.Count > 40 ? $" (+{r.ScriptPacks.Count - 40} more)" : "")} |");
        sb.AppendLine($"| Images | {a.Images:N0} ({CiaBuilder.FormatSize(a.ImageBytes)} on disk, {CiaBuilder.FormatSize(a.DecodedImageBytes)} if all decoded) |");
        sb.AppendLine($"| Audio | {a.AudioOgg:N0} OGG, {a.AudioWav:N0} WAV, {a.AudioMidi:N0} MIDI, {a.AudioOther:N0} other ({CiaBuilder.FormatSize(a.AudioBytes)}) |");
        sb.AppendLine($"| Maps / movies / fonts | {a.Maps} / {a.Movies} / {a.Fonts} |");
        sb.AppendLine($"| Total size | {CiaBuilder.FormatSize(a.TotalBytes)} |");
        sb.AppendLine();

        sb.AppendLine("### Findings").AppendLine();
        if (r.Findings.Count == 0) sb.AppendLine("Nothing unusual found.");
        foreach (var f in r.Findings)
        {
            var where = f.Scripts.Count == 0 ? ""
                : $" *(in {string.Join(", ", f.Scripts.Take(6).Select(Escape))}{(f.Scripts.Count > 6 ? $", +{f.Scripts.Count - 6} more" : "")})*";
            sb.AppendLine($"- **{f.Severity}** · {f.Area}: {Escape(f.Message)}{where}");
        }
        sb.AppendLine();

        var custom = r.Scripts.Where(s => s.IsCustom).OrderByDescending(s => s.Lines).Take(15).ToList();
        if (custom.Count > 0)
        {
            sb.AppendLine("### Largest custom scripts").AppendLine();
            sb.AppendLine("| # | Section | Lines |").AppendLine("|---:|---|---:|");
            foreach (var s in custom) sb.AppendLine($"| {s.Index} | {Escape(s.Name)} | {s.Lines:N0} |");
            sb.AppendLine();
        }
    }

    private static string Escape(string text) => text.Replace("|", "\\|").Replace("\r", "").Replace("\n", " ");
}
