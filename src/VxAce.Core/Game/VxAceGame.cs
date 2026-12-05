using RpgCiaBuilder.Core.Text;
using VxAce.Core.Archives;

namespace VxAce.Core.Game;

/// <param name="Path">Game-relative path with forward slashes, e.g. "Graphics/Characters/Actor1.png".</param>
public sealed record GameFile(string Path, long Size, bool InArchive);

/// <summary>
/// A VX Ace game folder, with loose files and Game.rgss3a merged into one view. The archive wins
/// when a file exists in both, matching how the engine resolves files for packed games.
/// </summary>
public sealed class VxAceGame : IDisposable
{
    private readonly Dictionary<string, GameFile> _files = new(StringComparer.OrdinalIgnoreCase);

    private VxAceGame(string root, Rgss3aArchive? archive)
    {
        Root = root;
        Archive = archive;

        foreach (var file in Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories))
        {
            var rel = System.IO.Path.GetRelativePath(root, file).Replace('\\', '/');
            _files[rel] = new GameFile(rel, new FileInfo(file).Length, InArchive: false);
        }
        if (archive is not null)
        {
            foreach (var e in archive.Entries)
                _files[e.Name] = new GameFile(e.Name, e.Size, InArchive: true);
        }

        var ini = System.IO.Path.Combine(root, "Game.ini");
        Title = IniFile.ReadValue(ini, "Game", "Title");
        Rtp = IniFile.ReadValue(ini, "Game", "RTP");
    }

    public string Root { get; }
    public Rgss3aArchive? Archive { get; }
    public string? Title { get; }
    public string? Rtp { get; }
    public bool IsPacked => Archive is not null;
    public IEnumerable<GameFile> Files => _files.Values;

    public static bool LooksLikeVxAce(string root) =>
        File.Exists(System.IO.Path.Combine(root, "Game.rgss3a")) ||
        File.Exists(System.IO.Path.Combine(root, "Data", "Scripts.rvdata2"));

    /// <summary>Opens a VX Ace game. Accepts the game folder, a file in it, or a folder that wraps it.</summary>
    public static VxAceGame Open(string path)
    {
        var full = System.IO.Path.GetFullPath(path);
        var root = File.Exists(full) ? System.IO.Path.GetDirectoryName(full)! : full;
        if (!Directory.Exists(root)) throw new DirectoryNotFoundException($"Folder not found: {root}");

        if (!LooksLikeVxAce(root))
        {
            root = Directory.EnumerateDirectories(root).FirstOrDefault(LooksLikeVxAce)
                ?? throw new InvalidDataException("Not a VX Ace game (no Game.rgss3a or Data/Scripts.rvdata2).");
        }

        var archivePath = System.IO.Path.Combine(root, "Game.rgss3a");
        var archive = File.Exists(archivePath) ? Rgss3aArchive.Open(archivePath) : null;
        return new VxAceGame(root, archive);
    }

    public GameFile? Find(string path) => _files.GetValueOrDefault(path.Replace('\\', '/'));

    public IEnumerable<GameFile> FilesUnder(string folder)
    {
        var prefix = folder.TrimEnd('/') + "/";
        return _files.Values.Where(f => f.Path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase));
    }

    public byte[] ReadFile(string path) => ReadFile(path, int.MaxValue);

    /// <summary>Reads up to <paramref name="maxBytes"/> from the start of a file (from the archive or disk).</summary>
    public byte[] ReadFile(string path, int maxBytes)
    {
        var file = Find(path) ?? throw new FileNotFoundException($"{path} is not in the game.");
        if (file.InArchive)
        {
            var entry = Archive!.Find(file.Path)!;
            return Archive.Read(entry, Math.Min(maxBytes, entry.Size));
        }

        using var fs = File.OpenRead(System.IO.Path.Combine(Root, file.Path));
        var count = (int)Math.Min(maxBytes, fs.Length);
        var buffer = new byte[count];
        fs.ReadExactly(buffer);
        return buffer;
    }

    public void Dispose() => Archive?.Dispose();
}
