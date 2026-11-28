using System.Numerics;
using System.Reflection;
using System.Text.Json.Nodes;
using Tdf;

namespace GoldenGen;

// How BlazeSDK's TdfEncoder (heat1Bug on, as Blaze3 uses it) sees a C# type, mirrored here so
// the JSON value tree and the schema say exactly what the encoder writes.
internal static class TdfModel
{
    public const BindingFlags All = BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public;

    // TdfEncoder.GetTdfBaseType. Skip = TDF_TYPE_MAX: the encoder silently leaves such a field out
    // (TimeValue fields, for one: the TimeValue branch tests BaseType, which is object).
    public enum K { Int = 0, String = 1, Blob = 2, Struct = 3, List = 4, Map = 5, Union = 6, Variable = 7, ObjType = 8, ObjId = 9, Float = 10, Skip = 12 }

    public static K Kind(Type t)
    {
        switch (Type.GetTypeCode(t))
        {
            case TypeCode.Boolean: case TypeCode.SByte: case TypeCode.Byte: case TypeCode.Int16: case TypeCode.UInt16:
            case TypeCode.Int32: case TypeCode.UInt32: case TypeCode.Int64: case TypeCode.UInt64:
                return K.Int;
            case TypeCode.Single: return K.Float;
            case TypeCode.String: return K.String;
        }
        if (t.IsGenericType)
        {
            var g = t.GetGenericTypeDefinition();
            if (g == typeof(List<>)) return K.List;
            if (g == typeof(Dictionary<,>) || g == typeof(SortedDictionary<,>)) return K.Map;
        }
        if (t.GetCustomAttribute<TdfStruct>() != null) return K.Struct;
        if (t == typeof(byte[])) return K.Blob;
        if (t == typeof(BlazeObjectType)) return K.ObjType;
        if (t == typeof(BlazeObjectId)) return K.ObjId;
        if (t.BaseType == typeof(TdfUnion)) return K.Union;
        if (t.BaseType == typeof(TimeValue)) return K.Int;
        if (t == typeof(object) || Nullable.GetUnderlyingType(t) == typeof(object)) return K.Variable;
        return K.Skip;
    }

    // A list's element type byte: the heat1 bug writes STRUCT for unions, lists and maps.
    public static K ListElementByte(Type elem)
    {
        var k = Kind(elem);
        return k is K.Union or K.List or K.Map ? K.Struct : k;
    }

    // Tagged fields in the encoder's order (OrderBy on the tag string, default comparer).
    public static List<(string Tag, FieldInfo Field)> Fields(Type t) =>
        t.GetFields(All).Select(f => (tag: f.GetCustomAttribute<TdfMember>(), f)).Where(x => x.tag != null)
            .Select(x => (x.tag.Tag, x.f)).OrderBy(x => x.Tag).ToList();

    public static List<(byte Id, FieldInfo Field, Type Member)> UnionMembers(Type t) =>
        t.GetFields(All).Select(f => (u: f.GetCustomAttribute<TdfUnion>(), f))
            .Where(x => x.u != null && x.f.FieldType.IsGenericType && x.f.FieldType.GetGenericTypeDefinition() == typeof(Nullable<>))
            .Select(x => (x.u.ActiveMember, x.f, x.f.FieldType.GetGenericArguments()[0])).OrderBy(x => x.ActiveMember).ToList();

    public static uint TdfId(Type t) => t.GetCustomAttribute<TdfStruct>()?.TdfId ?? 0;

    // ---- the value tree (the shape rinkside-blaze-proto's Value serializes to) ----

    public static JsonNode Value(object v, Type declared)
    {
        var k = Kind(declared);
        switch (k)
        {
            case K.Int:
                BigInteger i = v switch
                {
                    bool b => b ? 1 : 0,
                    _ => Type.GetTypeCode(v.GetType()) is TypeCode.SByte or TypeCode.Int16 or TypeCode.Int32 or TypeCode.Int64
                        ? Convert.ToInt64(v) : Convert.ToUInt64(v)
                };
                return new JsonObject { ["t"] = "int", ["v"] = i.ToString() };
            case K.String: return new JsonObject { ["t"] = "str", ["v"] = (string)v };
            case K.Blob: return new JsonObject { ["t"] = "blob", ["v"] = Convert.ToHexString((byte[])v).ToLowerInvariant() };
            case K.Float: return new JsonObject { ["t"] = "float", ["v"] = BitConverter.SingleToUInt32Bits((float)v) };
            case K.ObjType:
            {
                var o = (BlazeObjectType)v;
                return new JsonObject { ["t"] = "otype", ["c"] = o.Component, ["ty"] = o.Type };
            }
            case K.ObjId:
            {
                var o = (BlazeObjectId)v;
                return new JsonObject { ["t"] = "oid", ["c"] = o.Type.Component, ["ty"] = o.Type.Type, ["id"] = o.Id.ToString() };
            }
            case K.Struct: return Struct(v);
            case K.Union:
            {
                var u = (TdfUnion)v;
                var inner = u.GetValue();
                return new JsonObject
                {
                    ["t"] = "union", ["m"] = inner != null ? u.ActiveMember : 0x7F,
                    ["v"] = inner != null ? Struct(inner) : null
                };
            }
            case K.List:
            {
                var elem = declared.GetGenericArguments()[0];
                var items = new JsonArray();
                foreach (var item in (System.Collections.IList)v) items.Add(Value(item, elem));
                return new JsonObject { ["t"] = "list", ["e"] = (int)ListElementByte(elem), ["v"] = items };
            }
            case K.Map:
            {
                var args = declared.GetGenericArguments();
                var pairs = new JsonArray();
                foreach (var item in (System.Collections.IEnumerable)v)
                {
                    var key = item.GetType().GetProperty("Key")!.GetValue(item)!;
                    var val = item.GetType().GetProperty("Value")!.GetValue(item)!;
                    pairs.Add(new JsonArray(Value(key, args[0]), Value(val, args[1])));
                }
                return new JsonObject { ["t"] = "map", ["k"] = (int)Kind(args[0]), ["vt"] = (int)Kind(args[1]), ["v"] = pairs };
            }
            case K.Variable:
            {
                var rt = v.GetType();
                return new JsonObject { ["t"] = "var", ["id"] = TdfId(rt), ["v"] = Value(v, rt) };
            }
            default: throw new NotSupportedException(declared.FullName);
        }
    }

    public static JsonObject Struct(object v)
    {
        var fields = new JsonArray();
        foreach (var (tag, f) in Fields(v.GetType()))
        {
            var fv = f.GetValue(v);
            if (fv == null || Kind(f.FieldType) == K.Skip) continue;
            fields.Add(new JsonArray(tag, Value(fv, f.FieldType)));
        }
        return new JsonObject { ["t"] = "struct", ["f"] = fields };
    }

    // ---- the schema: what a decoder needs to resolve heat1 lists, and the port's type list ----

    public static JsonNode Ty(Type t, HashSet<Type> seen)
    {
        var k = Kind(t);
        switch (k)
        {
            case K.Struct:
                seen.Add(t);
                return new JsonObject { ["k"] = "struct", ["n"] = Name(t) };
            case K.Union:
                seen.Add(t);
                return new JsonObject { ["k"] = "union", ["n"] = Name(t) };
            case K.List: return new JsonObject { ["k"] = "list", ["e"] = Ty(t.GetGenericArguments()[0], seen) };
            case K.Map:
            {
                var a = t.GetGenericArguments();
                return new JsonObject { ["k"] = "map", ["key"] = Ty(a[0], seen), ["val"] = Ty(a[1], seen) };
            }
            case K.Int:
            {
                // The integer's C# width (and enum) for the typed Rust structs; the wire has none.
                var o = new JsonObject { ["k"] = "int", ["w"] = Width(t) };
                if (t.IsEnum)
                {
                    Enums.Add(t);
                    o["enum"] = Name(t);
                }
                return o;
            }
            default:
                return new JsonObject { ["k"] = k switch
                {
                    K.Int => "int", K.String => "string", K.Blob => "blob", K.Float => "float", K.ObjType => "otype",
                    K.ObjId => "oid", K.Variable => "var", _ => "skip"
                } };
        }
    }

    // Enums the schema's members use (Program writes their values).
    public static readonly HashSet<Type> Enums = [];

    public static string Width(Type t) => Type.GetTypeCode(t) switch
    {
        TypeCode.Boolean => "bool", TypeCode.SByte => "i8", TypeCode.Byte => "u8", TypeCode.Int16 => "i16",
        TypeCode.UInt16 => "u16", TypeCode.Int32 => "i32", TypeCode.UInt32 => "u32", TypeCode.UInt64 => "u64",
        _ => "i64" // Int64, and TimeValue (never encoded)
    };

    public static string Name(Type t) => t.FullName!.Replace('+', '.');
}
