using System.Globalization;
using System.Numerics;
using System.Text;

namespace VxAce.Core.Ruby;

/// <summary>
/// Reads Ruby Marshal format 4.8, which every .rvdata2 file uses. Object identity is preserved:
/// '@' links return the same .NET instance, so shared and cyclic references come out intact.
/// </summary>
public sealed class MarshalReader
{
    private readonly byte[] _data;
    private int _pos;
    private readonly List<RubySymbol> _symbols = [];
    private readonly List<object?> _objects = [];

    private MarshalReader(byte[] data) => _data = data;

    public static object? Load(byte[] data)
    {
        if (data.Length < 2 || data[0] != 4 || data[1] != 8)
            throw new InvalidDataException("Not Ruby Marshal 4.8 data.");
        var reader = new MarshalReader(data) { _pos = 2 };
        return reader.ReadValue();
    }

    private object? ReadValue()
    {
        int at = _pos;
        byte type = ReadByte();
        switch ((char)type)
        {
            case '0': return null;
            case 'T': return true;
            case 'F': return false;
            case 'i': return (long)ReadInt();
            case ':': return ReadSymbolBody();
            case ';': return Symbol(ReadInt());
            case '@':
            {
                int index = ReadInt();
                if (index < 0 || index >= _objects.Count) throw Corrupt($"bad object link {index}", at);
                return _objects[index];
            }
            case 'I':
            {
                var obj = ReadValue();
                int count = ReadInt();
                for (int i = 0; i < count; i++)
                {
                    var name = ReadSymbol().Name;
                    var value = ReadValue();
                    var str = obj as RubyString ?? (obj as RubyRegexp)?.Source;
                    if (str is not null && name == "E") str.Encoding = value is true ? "UTF-8" : "US-ASCII";
                    else if (str is not null && name == "encoding") str.Encoding = (value as RubyString)?.Text;
                    else if (obj is RubyObject o) o.Ivars[name] = value;
                }
                return obj;
            }
            case '"': return Register(new RubyString(ReadBytes()));
            case '[':
            {
                int count = ReadInt();
                var array = Register(new RubyArray(Math.Min(count, 1 << 16)));
                for (int i = 0; i < count; i++) array.Add(ReadValue());
                return array;
            }
            case '{':
            case '}':
            {
                int count = ReadInt();
                var hash = Register(new RubyHash());
                for (int i = 0; i < count; i++)
                {
                    var key = ReadValue();
                    hash.Pairs.Add(new(key, ReadValue()));
                }
                if (type == '}') hash.Default = ReadValue();
                return hash;
            }
            case 'f':
            {
                var text = Encoding.ASCII.GetString(ReadBytes());
                int nul = text.IndexOf('\0');
                if (nul >= 0) text = text[..nul];
                double d = text switch
                {
                    "nan" => double.NaN,
                    "inf" => double.PositiveInfinity,
                    "-inf" => double.NegativeInfinity,
                    _ => double.Parse(text, NumberStyles.Float, CultureInfo.InvariantCulture),
                };
                Register<object>(d);
                return d;
            }
            case 'l':
            {
                char sign = (char)ReadByte();
                int shorts = ReadInt();
                var value = new BigInteger(ReadRaw(shorts * 2), isUnsigned: true, isBigEndian: false);
                if (sign == '-') value = -value;
                Register<object>(value);
                return value;
            }
            case '/':
            {
                var source = new RubyString(ReadBytes());
                return Register(new RubyRegexp(source, ReadByte()));
            }
            case 'o':
            {
                var obj = Register(new RubyObject(ReadSymbol().Name));
                int count = ReadInt();
                for (int i = 0; i < count; i++)
                {
                    var name = ReadSymbol().Name;
                    obj.Ivars[name] = ReadValue();
                }
                return obj;
            }
            case 'u':
            {
                var className = ReadSymbol().Name;
                return Register(new RubyUserData(className, ReadBytes()));
            }
            case 'U':
            {
                var obj = Register(new RubyUserMarshal(ReadSymbol().Name));
                obj.Data = ReadValue();
                return obj;
            }
            case 'S':
            {
                var obj = Register(new RubyStruct(ReadSymbol().Name));
                int count = ReadInt();
                for (int i = 0; i < count; i++)
                {
                    var name = ReadSymbol().Name;
                    obj.Members[name] = ReadValue();
                }
                return obj;
            }
            case 'd':
            {
                var obj = Register(new RubyData(ReadSymbol().Name));
                obj.Data = ReadValue();
                return obj;
            }
            case 'e': // object extended with a module: keep the object
                ReadSymbol();
                return ReadValue();
            case 'C': // instance of a String/Array/Hash subclass: keep the underlying value
                ReadSymbol();
                return ReadValue();
            case 'c':
            case 'm':
            case 'M':
                return Register(new RubyClassRef(Encoding.UTF8.GetString(ReadBytes()), type != 'c'));
            default:
                throw Corrupt($"unknown type byte 0x{type:X2}", at);
        }
    }

    private RubySymbol ReadSymbol()
    {
        int at = _pos;
        byte type = ReadByte();
        switch ((char)type)
        {
            case ':': return ReadSymbolBody();
            case ';': return Symbol(ReadInt());
            case 'I': // symbol with an encoding ivar
            {
                var symbol = ReadSymbol();
                int count = ReadInt();
                for (int i = 0; i < count; i++)
                {
                    ReadSymbol();
                    ReadValue();
                }
                return symbol;
            }
            default:
                throw Corrupt($"expected a symbol, found 0x{type:X2}", at);
        }
    }

    private RubySymbol ReadSymbolBody()
    {
        var symbol = new RubySymbol(Encoding.UTF8.GetString(ReadBytes()));
        _symbols.Add(symbol);
        return symbol;
    }

    private RubySymbol Symbol(int index) =>
        index >= 0 && index < _symbols.Count ? _symbols[index] : throw Corrupt($"bad symbol link {index}", _pos);

    private T Register<T>(T obj)
    {
        _objects.Add(obj);
        return obj;
    }

    /// <summary>Marshal's packed integer.</summary>
    private int ReadInt()
    {
        sbyte c = (sbyte)ReadByte();
        if (c == 0) return 0;
        if (c > 0)
        {
            if (c > 4) return c - 5;
            int x = 0;
            for (int i = 0; i < c; i++) x |= ReadByte() << (8 * i);
            return x;
        }
        if (c < -4) return c + 5;
        long y = -1;
        for (int i = 0; i < -c; i++)
        {
            y &= ~(0xFFL << (8 * i));
            y |= (long)ReadByte() << (8 * i);
        }
        return (int)y;
    }

    private byte[] ReadBytes() => ReadRaw(ReadInt());

    private byte[] ReadRaw(int count)
    {
        if (count < 0 || _pos + count > _data.Length) throw Corrupt($"length {count} runs past the end", _pos);
        var bytes = _data.AsSpan(_pos, count).ToArray();
        _pos += count;
        return bytes;
    }

    private byte ReadByte() => _pos < _data.Length ? _data[_pos++] : throw Corrupt("unexpected end of data", _pos);

    private static InvalidDataException Corrupt(string what, int at) => new($"Marshal data corrupt at byte {at}: {what}.");
}
