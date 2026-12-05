namespace VxAce.Core.Analysis;

public enum Severity
{
    /// <summary>Can't work without rewriting part of the game.</summary>
    Blocker,
    /// <summary>Needs a specific, non-trivial feature in the runtime.</summary>
    Major,
    /// <summary>Needs a small shim or emulation in the runtime.</summary>
    Minor,
    Info,
}

public sealed record Finding(Severity Severity, string Area, string Message, IReadOnlyList<string> Scripts);

/// <param name="Dll">DLL name as the script wrote it, lower-cased without ".dll".</param>
public sealed record NativeCall(string Dll, string Function, string Script, Severity Severity, string Assessment);

public sealed record ScriptSummary(int Index, string Name, int Lines, bool IsCustom);

public sealed class AssetStats
{
    public int Images { get; set; }
    public long ImageBytes { get; set; }
    /// <summary>Sum of width × height × 4 for every image: what loading them all would cost in RAM.</summary>
    public long DecodedImageBytes { get; set; }
    public int ImagesOver1024 { get; set; }
    public int UnreadableImages { get; set; }
    public string? UnreadableExample { get; set; }
    public string? LargestImage { get; set; }
    public int LargestImageWidth { get; set; }
    public int LargestImageHeight { get; set; }

    public int AudioOgg { get; set; }
    public int AudioWav { get; set; }
    public int AudioMidi { get; set; }
    public int AudioOther { get; set; }
    public long AudioBytes { get; set; }

    public int Movies { get; set; }
    public int Fonts { get; set; }
    public List<string> FontNames { get; } = [];
    public int Maps { get; set; }
    public long TotalBytes { get; set; }
}

public sealed class CompatibilityReport
{
    public required string Root { get; init; }
    public required string Title { get; init; }
    public bool Packed { get; init; }
    public int ArchiveFiles { get; init; }

    public int Width { get; set; } = 544;
    public int Height { get; set; } = 416;
    public string ResolutionSource { get; set; } = "VX Ace default";

    public List<ScriptSummary> Scripts { get; } = [];
    /// <summary>.rb files the game loads from disk at runtime (counted in <see cref="Scripts"/> too).</summary>
    public int ExternalScriptFiles { get; set; }
    public List<NativeCall> NativeCalls { get; } = [];
    public List<string> BundledDlls { get; } = [];
    public List<string> ScriptPacks { get; } = [];
    public List<Finding> Findings { get; } = [];
    public AssetStats Assets { get; } = new();

    public int CustomScriptCount => Scripts.Count(s => s.IsCustom);
    public int CustomLines => Scripts.Where(s => s.IsCustom).Sum(s => s.Lines);

    /// <summary>Scale that fits the game's screen onto the 3DS top screen (400×240).</summary>
    public double TopScreenScale => Math.Min(400.0 / Width, 240.0 / Height);

    public int Count(Severity s) => Findings.Count(f => f.Severity == s);

    public string Verdict =>
        Count(Severity.Blocker) > 0 ? "Not convertible without rewriting parts of the game"
        : Count(Severity.Major) > 0 ? "Possible, once the runtime supports the major items below"
        : "Good candidate: needs only the standard runtime";
}
