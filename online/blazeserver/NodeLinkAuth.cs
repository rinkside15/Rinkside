#nullable enable
using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Zamboni3;

// One direction of a node link session (documentation/servers/orchestrator-design.md section 10; the twin of
// rinkside-node's auth.rs). A frame is "<64 hex MAC> <json>\n" with
// MAC = HMAC-SHA256(session key, dir || seq_be64 || json). The key is fresh per connection
// and seq is implicit, so a replayed or reordered frame fails its MAC.
public sealed class LinkChannel
{
    public const byte FromNode = 1, FromBlaze = 2;
    private readonly byte[] _key;
    private readonly byte _dir;
    private ulong _seq;

    public LinkChannel(byte[] key, byte dir)
    {
        _key = key;
        _dir = dir;
    }

    public static byte[] SessionKey(byte[] nodeKey, byte[] blazeNonce, byte[] nodeNonce) =>
        HMACSHA256.HashData(nodeKey, (byte[])[.. "rinkside-link-v1"u8, .. blazeNonce, .. nodeNonce]);

    private byte[] Mac(ReadOnlySpan<byte> json)
    {
        var data = new byte[9 + json.Length];
        data[0] = _dir;
        BinaryPrimitives.WriteUInt64BigEndian(data.AsSpan(1), _seq);
        json.CopyTo(data.AsSpan(9));
        return HMACSHA256.HashData(_key, data);
    }

    public byte[] Seal(string json)
    {
        var body = Encoding.UTF8.GetBytes(json);
        var tag = Mac(body);
        _seq++;
        return [.. Encoding.ASCII.GetBytes(Convert.ToHexString(tag).ToLowerInvariant() + " "), .. body, (byte)'\n'];
    }

    // A frame without its LF; null when it does not verify (the caller closes the link).
    public JsonElement? Open(byte[] line)
    {
        if (line.Length < 65 || line[64] != (byte)' ') return null;
        byte[] tag;
        try { tag = Convert.FromHexString(Encoding.ASCII.GetString(line, 0, 64)); }
        catch (FormatException) { return null; }
        if (!CryptographicOperations.FixedTimeEquals(tag, Mac(line.AsSpan(65)))) return null;
        _seq++;
        try { return JsonDocument.Parse(line.AsMemory(65)).RootElement.Clone(); }
        catch (JsonException) { return null; }
    }
}
