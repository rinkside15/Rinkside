using System.Security.Cryptography;
using System.Text;

namespace ZamboniDedicated;

// An observer's pass (documentation/archive/netcode-research/observer-spec.md, section 2): Blaze mints it, the
// relay checks it with the same shared key, so the two never talk about observers.
// Token = "<gameId>:<expiryUnix>:<mac>:<name>", mac = the first 32 lowercase hex characters of
// HMAC-SHA256(key, "<gameId>:<expiryUnix>:<name>").
public static class ObserverToken
{
    public static string Mac(string key, ulong gameId, long expiryUnix, string name) =>
        Convert.ToHexString(HMACSHA256.HashData(Encoding.UTF8.GetBytes(key),
            Encoding.UTF8.GetBytes($"{gameId}:{expiryUnix}:{name}")))[..32].ToLowerInvariant();

    public static string Make(string key, ulong gameId, long expiryUnix, string name) =>
        $"{gameId}:{expiryUnix}:{Mac(key, gameId, expiryUnix, name)}:{name}";

    // null when the token is good for this game now, else why not: bad-token, wrong-game or expired.
    public static string? Check(string key, string token, ulong gameId, long nowUnix, out string name)
    {
        name = "";
        var parts = token.Split(':', 4);
        if (parts.Length != 4 || !ulong.TryParse(parts[0], out var game) || !long.TryParse(parts[1], out var expiry) ||
            parts[3].Length == 0)
            return "bad-token";
        var expected = Encoding.ASCII.GetBytes(Mac(key, game, expiry, parts[3]));
        if (!CryptographicOperations.FixedTimeEquals(expected, Encoding.ASCII.GetBytes(parts[2]))) return "bad-token";
        if (game != gameId) return "wrong-game";
        if (expiry <= nowUnix) return "expired";
        name = parts[3];
        return null;
    }
}
