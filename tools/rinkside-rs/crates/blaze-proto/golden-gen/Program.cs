using System.Text.Json;
using System.Text.Json.Nodes;
using Blaze3SDK;
using Blaze3SDK.Blaze.Util;
using BlazeCommon;
using GoldenGen;
using Tdf;

// Usage: golden-gen <repo root> <fixtures dir>
// BlazeSDK and ZamboniCommonComponents are read from beside the repo root (their sources only
// for the size count). Writes inventory.json, schema.json, golden.jsonl + tdf/*.bin, frames.jsonl + frames/*.bin.
if (args.Length != 2)
{
    Console.Error.WriteLine("usage: golden-gen <repo root> <fixtures dir>");
    return 2;
}
var repo = Path.GetFullPath(args[0]);
var outDir = Path.GetFullPath(args[1]);
var parent = Path.GetDirectoryName(repo)!;
string[] sdkRoots = [Path.Combine(parent, "BlazeSDK", "Blaze3SDK"), Path.Combine(parent, "ZamboniCommonComponents")];

var inventory = new Inventory();
var inventoryJson = inventory.Build(repo, sdkRoots);
Directory.CreateDirectory(outDir);
var indented = new JsonSerializerOptions { WriteIndented = true };
// .NET 8 indents with CRLF on Windows; the fixtures are LF everywhere.
string Lf(JsonNode n) => n.ToJsonString(indented).Replace("\r\n", "\n") + "\n";
File.WriteAllText(Path.Combine(outDir, "inventory.json"), Lf(inventoryJson));

// ---- schema of every type in the closure ----
var structs = new JsonObject();
var unions = new JsonObject();
var tdfIds = new JsonObject();
var pending = new HashSet<Type>(inventory.Closure);
var done = new HashSet<Type>();
while (pending.Count > 0)
{
    var t = pending.OrderBy(x => x.FullName).First();
    pending.Remove(t);
    if (!done.Add(t)) continue;
    var seen = new HashSet<Type>();
    if (TdfModel.Kind(t) == TdfModel.K.Union)
    {
        var members = new JsonArray();
        foreach (var (id, f, m) in TdfModel.UnionMembers(t))
        {
            seen.Add(m);
            members.Add(new JsonObject { ["id"] = id, ["name"] = f.Name, ["struct"] = TdfModel.Name(m) });
        }
        unions[TdfModel.Name(t)] = new JsonObject { ["members"] = members };
    }
    else
    {
        var fields = new JsonArray();
        foreach (var (tag, f) in TdfModel.Fields(t))
            fields.Add(new JsonObject { ["tag"] = tag, ["name"] = f.Name, ["ty"] = TdfModel.Ty(f.FieldType, seen) });
        var id = TdfModel.TdfId(t);
        var def = new JsonObject { ["tdf_id"] = id, ["fields"] = fields };
        // A class (not a C# struct) member can be null, which the encoder leaves out.
        if (!t.IsValueType) def["class"] = true;
        structs[TdfModel.Name(t)] = def;
        if (id != 0) tdfIds[id.ToString()] = TdfModel.Name(t);
    }
    foreach (var s in seen) if (!done.Contains(s)) pending.Add(s);
}
var (structCount, unionCount) = (structs.Count, unions.Count);
// Enum values for the typed Rust structs (named constants; the wire carries the integer).
var enums = new JsonObject();
foreach (var t in TdfModel.Enums)
{
    var values = new JsonObject();
    foreach (var v in Enum.GetValues(t))
        values[Enum.GetName(t, v)!] = Type.GetTypeCode(t) == TypeCode.UInt64 ? Convert.ToUInt64(v).ToString() : Convert.ToInt64(v).ToString();
    enums[TdfModel.Name(t)] = new JsonObject { ["w"] = TdfModel.Width(t), ["values"] = values };
}
File.WriteAllText(Path.Combine(outDir, "schema.json"),
    Lf(new JsonObject { ["structs"] = Sorted(structs), ["unions"] = Sorted(unions), ["tdf_ids"] = Sorted(tdfIds), ["enums"] = Sorted(enums) }));

// ---- TDF golden cases ----
var factory = new TdfFactory();
foreach (var t in inventory.VariableTargets) factory.RegisterTdfType(t);
var encoder = factory.CreateEncoder(true);
var decoder = factory.CreateDecoder(true);
var filler = new Filler(inventory.VariableTargets);
var tdfDir = Path.Combine(outDir, "tdf");
RecreateDir(tdfDir);
// Types added after the first fixtures, in the order they came: their cases go last and have their own
// filler, so every other case and frame keeps its name and its bytes (a filler's counter runs on from
// case to case).
string[] late = ["Blaze3SDK.Blaze.GameManager.GetUserSetGameListSubscriptionRequest",
    "ZamboniUltimateTeam.Requests.GetGameRewardsRequest", "ZamboniUltimateTeam.Responses.GetGameRewardsResponse",
    "Zamboni3.Components.Blaze.OverallSeasonInfo"];
var lateFiller = new Filler(inventory.VariableTargets);
// Types whose members changed after their cases were made, with the values their old shape took
// from the filler: they keep their place but fill from a filler of their own, and the main one
// skips what they took before, so the cases after them keep their bytes.
var reshaped = new Dictionary<string, int> { ["Zamboni3.Components.Blaze.RecentGames"] = 2 };
var reshapedFiller = new Filler(inventory.VariableTargets);
var top = inventory.Requests.Concat(inventory.Responses).Concat(inventory.Notifications).Concat(inventory.VariableTargets)
    .Where(t => t != typeof(NullStruct) && TdfModel.Kind(t) == TdfModel.K.Struct).Distinct()
    .OrderBy(t => Array.IndexOf(late, t.FullName)).ThenBy(t => t.FullName).ToList();
var lines = new List<string>();
int index = 0, skipped = 0, roundtripDiffers = 0;
foreach (var t in top)
foreach (var variant in new[] { "default", "filled" })
{
    object value;
    byte[] bytes;
    try
    {
        if (variant == "default") value = Activator.CreateInstance(t)!;
        else if (late.Contains(t.FullName)) value = lateFiller.Fill(t, 0);
        else if (reshaped.TryGetValue(t.FullName!, out var took))
        {
            filler.Skip(took);
            value = reshapedFiller.Fill(t, 0);
        }
        else value = filler.Fill(t, 0);
        bytes = encoder.Encode(value);
    }
    catch (Exception e)
    {
        Console.Error.WriteLine($"skip {t.FullName} {variant}: {e.GetType().Name}: {e.Message}");
        skipped++;
        continue;
    }
    var name = $"{index++:D4}-{t.Name}-{variant}";
    File.WriteAllBytes(Path.Combine(tdfDir, name + ".bin"), bytes);
    // The SDK's own decode -> encode of the same bytes, for the record.
    bool same;
    byte[] again = [];
    try { same = (again = encoder.Encode(decoder.Decode(t, bytes))).AsSpan().SequenceEqual(bytes); }
    catch { same = false; }
    if (!same)
    {
        roundtripDiffers++;
        var at = 0;
        while (at < bytes.Length && at < again.Length && bytes[at] == again[at]) at++;
        Console.Error.WriteLine($"{name}: the SDK's decode+encode differs from byte {at} ({bytes.Length} vs {again.Length} bytes): " +
                                $"{Convert.ToHexString(bytes, Math.Max(0, at - 8), Math.Min(24, bytes.Length - Math.Max(0, at - 8)))} vs " +
                                $"{Convert.ToHexString(again, Math.Max(0, at - 8), Math.Min(24, again.Length - Math.Max(0, at - 8)))}");
    }
    lines.Add(new JsonObject
    {
        ["name"] = name, ["type"] = TdfModel.Name(t), ["file"] = "tdf/" + name + ".bin", ["len"] = bytes.Length,
        ["csharp_roundtrip"] = same, ["value"] = TdfModel.Struct(value)
    }.ToJsonString());
}
File.WriteAllText(Path.Combine(outDir, "golden.jsonl"), string.Join("\n", lines) + "\n");

// ---- framing golden cases ----
var framesDir = Path.Combine(outDir, "frames");
RecreateDir(framesDir);
var frameLines = new List<string>();
void Frame(string name, FireFrame frame, byte[] payload)
{
    var stream = new MemoryStream();
    new ProtoFirePacket(frame, payload).WriteTo(stream);
    var bytes = stream.ToArray();
    File.WriteAllBytes(Path.Combine(framesDir, name + ".bin"), bytes);
    frameLines.Add(new JsonObject
    {
        ["name"] = name, ["file"] = "frames/" + name + ".bin", ["component"] = frame.Component, ["command"] = frame.Command,
        ["error_code"] = frame.ErrorCode, ["msg_type"] = (int)frame.MsgType, ["user_index"] = frame.UserIndex,
        ["options"] = (int)frame.Options, ["msg_num"] = frame.MsgNum, ["context"] = frame.Context.ToString(),
        ["header_len"] = frame.HeaderSize, ["payload_len"] = payload.Length
    }.ToJsonString());
}
var preAuth = encoder.Encode(filler.Fill(typeof(PreAuthRequest), 0));
var request = new FireFrame { Component = 9, Command = 7, MsgNum = 1, MsgType = FireFrame.MessageType.MESSAGE };
Frame("request-preauth", request, preAuth);
Frame("reply-preauth", request.CreateResponseFrame(), encoder.Encode(filler.Fill(typeof(PreAuthResponse), 0)));
Frame("error-reply", new FireFrame { Component = 1, Command = 0x3C, MsgNum = 0xFFFFF, MsgType = FireFrame.MessageType.MESSAGE }
    .CreateResponseFrame((int)Blaze3RpcError.ERR_SYSTEM), []);
Frame("notification", new FireFrame { Component = 4, Command = 20, MsgType = FireFrame.MessageType.NOTIFICATION }, preAuth);
var withContext = new FireFrame { Component = 30722, Command = 20, MsgNum = 0xABCDE, UserIndex = 3, MsgType = FireFrame.MessageType.MESSAGE };
withContext.Options = FireFrame.Option.HAS_CONTEXT;
withContext.Context = 0x12345678;
Frame("context", withContext, preAuth);
var jumboContext = new FireFrame { Component = 2251, Command = 1, MsgNum = 2, MsgType = FireFrame.MessageType.REPLY };
jumboContext.Options = FireFrame.Option.HAS_CONTEXT | FireFrame.Option.JUMBO_CONTEXT;
jumboContext.Context = 0x0123456789ABCDEF;
Frame("jumbo-context", jumboContext, []);
var big = new byte[70000];
for (var i = 0; i < big.Length; i++) big[i] = (byte)(i * 7);
Frame("jumbo-size", new FireFrame { Component = 2251, Command = 2, MsgNum = 3, MsgType = FireFrame.MessageType.REPLY }, big);
var jumboBoth = new FireFrame { Component = 4, Command = 9, MsgNum = 4, MsgType = FireFrame.MessageType.MESSAGE };
jumboBoth.Options = FireFrame.Option.HAS_CONTEXT;
jumboBoth.Context = 0xCAFEBABE;
Frame("jumbo-size-context", jumboBoth, big);
File.WriteAllText(Path.Combine(outDir, "frames.jsonl"), string.Join("\n", frameLines) + "\n");

Console.WriteLine($"{lines.Count} TDF cases ({skipped} skipped, {roundtripDiffers} where the SDK's own decode+encode differs), " +
                  $"{frameLines.Count} frames, {structCount} structs + {unionCount} unions in the schema");
return 0;

static JsonObject Sorted(JsonObject o)
{
    var r = new JsonObject();
    foreach (var kv in o.OrderBy(kv => kv.Key, StringComparer.Ordinal).ToList())
    {
        o.Remove(kv.Key);
        r[kv.Key] = kv.Value;
    }
    return r;
}

static void RecreateDir(string dir)
{
    if (Directory.Exists(dir))
        foreach (var f in Directory.GetFiles(dir, "*.bin")) File.Delete(f);
    Directory.CreateDirectory(dir);
}
