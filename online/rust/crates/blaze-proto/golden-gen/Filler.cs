using System.Collections;
using Tdf;

namespace GoldenGen;

// Fills any TDF type with deterministic, varied values: every integer width at its edges (u64
// above i64::MAX, i64::MIN, 63/64 around the first varint byte), empty and non-ASCII strings,
// blobs, floats by bit pattern, every union member in turn, variables holding id'd report types,
// two-entry lists and maps that thin out with depth so the bytes stay small.
internal class Filler(IReadOnlyList<Type> variableTargets)
{
    private int _k;

    private static readonly object[] SBytes = [(sbyte)1, (sbyte)-5, sbyte.MaxValue, sbyte.MinValue, (sbyte)0];
    private static readonly object[] Bytes = [(byte)1, (byte)200, byte.MaxValue, (byte)0];
    private static readonly object[] Shorts = [(short)300, (short)-300, short.MaxValue, short.MinValue];
    private static readonly object[] UShorts = [(ushort)300, ushort.MaxValue, (ushort)1];
    private static readonly object[] Ints = [70000, -70000, int.MaxValue, int.MinValue, 1];
    private static readonly object[] UInts = [70000u, uint.MaxValue, 0x80000000u, 7u];
    private static readonly object[] Longs = [1L << 40, -(1L << 40), long.MaxValue, long.MinValue, 63L, 64L, -63L, -64L];
    private static readonly object[] ULongs = [1UL << 40, ulong.MaxValue, 0xFEDCBA9876543210UL, 63UL, 64UL];
    private static readonly float[] Floats = [1.5f, -2.25f, 0f, 3.4e38f, 1e-10f, -0f];
    private static readonly string[] Strings = ["", "héllo ☃", "user_1", "a longer string with spaces", "127.0.0.1"];

    private object Pick(object[] table) => table[_k++ % table.Length];

    // Moves the counter on as n values would.
    public void Skip(int n) => _k += n;

    public object Fill(Type t, int depth)
    {
        if (t.IsEnum)
        {
            var values = Enum.GetValues(t);
            return values.Length == 0 ? Activator.CreateInstance(t) : values.GetValue(_k++ % values.Length);
        }
        switch (Type.GetTypeCode(t))
        {
            case TypeCode.Boolean: return _k++ % 2 == 0;
            case TypeCode.SByte: return Pick(SBytes);
            case TypeCode.Byte: return Pick(Bytes);
            case TypeCode.Int16: return Pick(Shorts);
            case TypeCode.UInt16: return Pick(UShorts);
            case TypeCode.Int32: return Pick(Ints);
            case TypeCode.UInt32: return Pick(UInts);
            case TypeCode.Int64: return Pick(Longs);
            case TypeCode.UInt64: return Pick(ULongs);
            case TypeCode.Single: return Floats[_k++ % Floats.Length];
            case TypeCode.String:
                var s = Strings[_k % Strings.Length];
                return _k++ % 7 == 0 ? s : s + "_" + _k;
        }
        switch (TdfModel.Kind(t))
        {
            case TdfModel.K.Blob:
            {
                var b = new byte[_k++ % 5 * 3];
                for (var i = 0; i < b.Length; i++) b[i] = (byte)((_k + i) * 37);
                return b;
            }
            case TdfModel.K.ObjType: return new BlazeObjectType((ushort)(_k++ % 30000), (ushort)(_k++ % 7));
            case TdfModel.K.ObjId: return new BlazeObjectId((long)Pick(Longs), (ushort)(_k++ % 30000), (ushort)(_k++ % 7));
            case TdfModel.K.List:
            {
                var list = (IList)Activator.CreateInstance(t)!;
                var elem = t.GetGenericArguments()[0];
                for (var i = 0; i < Count(depth); i++) list.Add(Fill(elem, depth + 1));
                return list;
            }
            case TdfModel.K.Map:
            {
                var map = (IDictionary)Activator.CreateInstance(t)!;
                var a = t.GetGenericArguments();
                for (var i = 0; i < Count(depth); i++)
                    for (var tries = 0; tries < 10; tries++)
                    {
                        var key = Fill(a[0], depth + 1);
                        if (map.Contains(key)) continue;
                        map.Add(key, Fill(a[1], depth + 1));
                        break;
                    }
                return map;
            }
            case TdfModel.K.Union:
            {
                var u = (TdfUnion)Activator.CreateInstance(t)!;
                var members = TdfModel.UnionMembers(t);
                // Every fifth union stays unset (0x7F).
                if (members.Count > 0 && _k++ % 5 != 4)
                    u.SetValue(Fill(members[_k % members.Count].Member, depth + 1));
                return u;
            }
            case TdfModel.K.Struct:
            {
                var v = Activator.CreateInstance(t)!;
                if (depth > 6) return v;
                foreach (var (_, f) in TdfModel.Fields(t))
                {
                    var k = TdfModel.Kind(f.FieldType);
                    if (k == TdfModel.K.Skip) continue;
                    if (k == TdfModel.K.Variable)
                    {
                        if (depth < 4 && variableTargets.Count > 0)
                            f.SetValue(v, Fill(variableTargets[_k++ % variableTargets.Count], depth + 1));
                        continue;
                    }
                    f.SetValue(v, Fill(f.FieldType, depth + 1));
                }
                return v;
            }
        }
        return null;
    }

    private static int Count(int depth) => depth < 3 ? 2 : depth < 5 ? 1 : 0;
}
