using System.Text;

namespace VxAce.Core.Ruby;

// .NET representations of Ruby Marshal values:
//   nil → null, true/false → bool, Integer → long or BigInteger, Float → double,
//   Symbol → RubySymbol, String → RubyString, Array → RubyArray, Hash → RubyHash,
//   plain objects (RPG::Map, …) → RubyObject, _dump'ed objects (Table, Color, Tone, Rect) → RubyUserData.

public sealed class RubySymbol(string name)
{
    public string Name { get; } = name;
    public override string ToString() => ":" + Name;
}

public sealed class RubyString(byte[] bytes)
{
    public byte[] Bytes { get; } = bytes;

    /// <summary>"UTF-8", "US-ASCII", another encoding name, or null for binary (ASCII-8BIT).</summary>
    public string? Encoding { get; set; }

    /// <summary>VX Ace text is UTF-8; binary strings are decoded as UTF-8 too, best effort.</summary>
    public string Text => System.Text.Encoding.UTF8.GetString(Bytes);

    public override string ToString() => Text;
}

public sealed class RubyArray : List<object?>
{
    public RubyArray(int capacity) : base(capacity) { }
}

public sealed class RubyHash
{
    public List<KeyValuePair<object?, object?>> Pairs { get; } = [];
    public object? Default { get; set; }
}

public sealed class RubyObject(string className)
{
    public string ClassName { get; } = className;

    /// <summary>Instance variables by name including the '@' (e.g. "@display_name").</summary>
    public Dictionary<string, object?> Ivars { get; } = new(StringComparer.Ordinal);

    public object? Get(string ivar) => Ivars.GetValueOrDefault(ivar.StartsWith('@') ? ivar : "@" + ivar);
    public string? GetString(string ivar) => (Get(ivar) as RubyString)?.Text;
    public long? GetInt(string ivar) => Get(ivar) as long?;

    public override string ToString() => $"#<{ClassName}>";
}

/// <summary>An object stored with _dump (type 'u'): the class decides the byte layout.</summary>
public sealed class RubyUserData(string className, byte[] data)
{
    public string ClassName { get; } = className;
    public byte[] Data { get; } = data;
    public override string ToString() => $"#<{ClassName} {Data.Length} bytes>";
}

/// <summary>An object stored with marshal_dump (type 'U').</summary>
public sealed class RubyUserMarshal(string className)
{
    public string ClassName { get; } = className;
    public object? Data { get; set; }
}

public sealed class RubyStruct(string className)
{
    public string ClassName { get; } = className;
    public Dictionary<string, object?> Members { get; } = new(StringComparer.Ordinal);
}

public sealed class RubyClassRef(string name, bool isModule)
{
    public string Name { get; } = name;
    public bool IsModule { get; } = isModule;
}

public sealed class RubyRegexp(RubyString source, int options)
{
    public RubyString Source { get; } = source;
    public int Options { get; } = options;
}

public sealed class RubyData(string className)
{
    public string ClassName { get; } = className;
    public object? Data { get; set; }
}
