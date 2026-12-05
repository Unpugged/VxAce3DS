using System.Text;

namespace VxAce.Core.Archives;

/// <param name="Name">Path inside the archive with forward slashes, e.g. "Data/Scripts.rvdata2".</param>
public sealed record ArchiveEntry(string Name, long Offset, int Size, uint Key);

/// <summary>
/// Reader for RPG Maker VX Ace's encrypted archive (Game.rgss3a, "RGSSAD" version 3).
///
/// Layout: "RGSSAD\0" + version byte 3, a uint32 seed (key = seed * 9 + 3), then entries of
/// offset, size, file key and name length, each XORed with the key, followed by the name
/// (each byte XORed with the matching byte of the key). An entry offset of 0 ends the table.
/// File data is XORed 4 bytes at a time with the file key, which advances as key * 7 + 3.
/// </summary>
public sealed class Rgss3aArchive : IDisposable
{
    private static readonly byte[] Magic = "RGSSAD\0"u8.ToArray();

    private readonly FileStream _stream;
    private readonly Dictionary<string, ArchiveEntry> _byName;

    private Rgss3aArchive(FileStream stream, List<ArchiveEntry> entries)
    {
        _stream = stream;
        Entries = entries;
        _byName = new Dictionary<string, ArchiveEntry>(StringComparer.OrdinalIgnoreCase);
        foreach (var e in entries) _byName[e.Name] = e;
    }

    public string Path => _stream.Name;
    public IReadOnlyList<ArchiveEntry> Entries { get; }

    public static bool IsRgss3a(string path)
    {
        try
        {
            using var fs = File.OpenRead(path);
            Span<byte> header = stackalloc byte[8];
            return fs.Read(header) == 8 && header[..7].SequenceEqual(Magic) && header[7] == 3;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    public static Rgss3aArchive Open(string path)
    {
        var fs = File.OpenRead(path);
        try
        {
            var br = new BinaryReader(fs, Encoding.UTF8, leaveOpen: true);
            var header = br.ReadBytes(8);
            if (header.Length != 8 || !header.AsSpan(0, 7).SequenceEqual(Magic))
                throw new InvalidDataException($"{System.IO.Path.GetFileName(path)} is not an RGSS archive.");
            if (header[7] != 3)
                throw new InvalidDataException($"RGSS archive version {header[7]} isn't VX Ace's (3). XP/VX archives use version 1.");

            uint key = unchecked(br.ReadUInt32() * 9 + 3);
            var entries = new List<ArchiveEntry>();
            long length = fs.Length;

            while (true)
            {
                uint offset = br.ReadUInt32() ^ key;
                if (offset == 0) break;
                uint size = br.ReadUInt32() ^ key;
                uint fileKey = br.ReadUInt32() ^ key;
                uint nameLength = br.ReadUInt32() ^ key;

                if (nameLength is 0 or > 4096 || offset + (long)size > length)
                    throw new InvalidDataException("RGSS archive file table is corrupt.");

                var name = br.ReadBytes((int)nameLength);
                for (int i = 0; i < name.Length; i++)
                    name[i] ^= (byte)(key >> (8 * (i % 4)));

                entries.Add(new ArchiveEntry(Encoding.UTF8.GetString(name).Replace('\\', '/'), offset, (int)size, fileKey));
            }
            return new Rgss3aArchive(fs, entries);
        }
        catch (EndOfStreamException)
        {
            fs.Dispose();
            throw new InvalidDataException("RGSS archive is truncated.");
        }
        catch
        {
            fs.Dispose();
            throw;
        }
    }

    public ArchiveEntry? Find(string name) => _byName.GetValueOrDefault(name.Replace('\\', '/'));

    /// <summary>Reads and decrypts a whole file.</summary>
    public byte[] Read(ArchiveEntry entry) => Read(entry, entry.Size);

    /// <summary>Reads and decrypts the first <paramref name="count"/> bytes (e.g. an image header).</summary>
    public byte[] Read(ArchiveEntry entry, int count)
    {
        count = Math.Min(count, entry.Size);
        var data = new byte[count];
        lock (_stream)
        {
            _stream.Position = entry.Offset;
            _stream.ReadExactly(data);
        }
        Decrypt(data, entry.Key);
        return data;
    }

    private static void Decrypt(byte[] data, uint key)
    {
        int i = 0;
        for (; i + 4 <= data.Length; i += 4)
        {
            uint v = BitConverter.ToUInt32(data, i) ^ key;
            BitConverter.TryWriteBytes(data.AsSpan(i), v);
            key = unchecked(key * 7 + 3);
        }
        for (int j = 0; i + j < data.Length; j++)
            data[i + j] ^= (byte)(key >> (8 * j));
    }

    public void Dispose() => _stream.Dispose();
}
