using System.Reflection;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using Blaze3SDK.Blaze.GameManager;
using BlazeCommon;
using Tdf;

namespace GoldenGen;

// Every component the server registers (Program.StartCoreServer, StartRedirectorServer), the
// commands each answers, the notifications the server code sends, and the closure of TDF types
// those need. Read by reflection from the built blazeserver, so it cannot drift from the code.
internal class Inventory
{
    // Program.cs registration order; "asm:type". CardHouse only runs with a database.
    private static readonly string[] Components =
    [
        "blazeserver:Zamboni3.Components.Blaze.RedirectorComponent",
        "blazeserver:Zamboni3.Components.Blaze.UtilComponent",
        "blazeserver:Zamboni3.Components.Blaze.AuthenticationComponent",
        "blazeserver:Zamboni3.Components.Blaze.UserSessionsComponent",
        "blazeserver:Zamboni3.Components.Blaze.RoomsComponent",
        "blazeserver:Zamboni3.Components.Blaze.MessagingComponent",
        "blazeserver:Zamboni3.Components.Blaze.CensusDataComponent",
        "blazeserver:Zamboni3.Components.Blaze.AssociationListsComponent",
        "blazeserver:Zamboni3.Components.Blaze.ClubsComponent",
        "blazeserver:Zamboni3.Components.Blaze.PlaygroupsComponent",
        "blazeserver:Zamboni3.Components.Blaze.StatsComponent",
        "blazeserver:Zamboni3.Components.Blaze.GameManager",
        "blazeserver:Zamboni3.Components.Blaze.GameReportingComponent",
        "blazeserver:Zamboni3.Components.Blaze.GameReportingLegacyComponent",
        "blazeserver:Zamboni3.Components.Blaze.LeagueComponent",
        "blazeserver:Zamboni3.Components.Blaze.SeasonalPlayComponent",
        "blazeserver:Zamboni3.Components.Blaze.SportsSeasonsComponent",
        "blazeserver:Zamboni3.Components.Blaze.SportsCupsComponent",
        "blazeserver:Zamboni3.Components.Blaze.OsdkTournamentsComponent",
        "blazeserver:Zamboni3.Components.Blaze.NewsComponent",
        "blazeserver:Zamboni3.Components.Blaze.SurveyComponent",
        "ZamboniCommonComponents:ZamboniCommonComponents.OSDKSettingsComponent",
        "ZamboniCommonComponents:ZamboniCommonComponents.OsdkOnlinePassComponent",
        "blazeserver:Zamboni3.Components.Blaze.TickerComponent",
        "ZamboniUltimateTeam:ZamboniUltimateTeam.CardHouseComponent",
    ];

    public readonly List<Type> Requests = [], Responses = [], Notifications = [];
    public readonly HashSet<Type> Closure = [];
    public readonly HashSet<Type> Enums = [];
    public readonly List<Type> VariableTargets = [];

    public JsonObject Build(string serverSourceRoot, string[] sdkSourceRoots)
    {
        var sent = SentNotificationNames(serverSourceRoot);
        var components = new JsonArray();
        int commandsAnswered = 0, commandsDeclared = 0;
        foreach (var spec in Components)
        {
            var (asm, name) = (spec.Split(':')[0], spec.Split(':')[1]);
            var type = Assembly.Load(asm).GetType(name, throwOnError: true)!;
            // The constructors only set the id and reflect over commands; GameManager's static
            // constructor starts its pairing timer, which finds an empty queue.
            var component = (IBlazeServerComponent)Activator.CreateInstance(type)!;
            var commands = new JsonArray();
            foreach (var m in type.GetMethods().Where(m => m.GetCustomAttribute<BlazeCommand>() != null).OrderBy(m => m.GetCustomAttribute<BlazeCommand>()!.Id))
            {
                var id = m.GetCustomAttribute<BlazeCommand>()!.Id;
                // getUserSetGameListSubscription is an SDK stub that ZamboniCoreServer answers before
                // dispatch (UserSetGameListAsync), with a GetGameListResponse.
                var elsewhere = name.EndsWith(".GameManager") && m.Name == "GetUserSetGameListSubscriptionAsync";
                // SDK stubs live in the nested "Server" class of a *ComponentBase and answer ERR_COMMAND_NOT_FOUND.
                var answered = elsewhere || !(m.DeclaringType!.IsNested && m.DeclaringType.Name == "Server");
                commandsDeclared++;
                var req = m.GetParameters()[0].ParameterType;
                var resp = elsewhere ? typeof(GetGameListResponse) : m.ReturnType.GetGenericArguments()[0];
                Type decodeAs = null;
                try { decodeAs = component.GetCommandRequestType(id); } catch { }
                if (answered)
                {
                    commandsAnswered++;
                    Requests.Add(decodeAs ?? req);
                    Responses.Add(resp);
                    Walk(decodeAs ?? req);
                    Walk(resp);
                }
                commands.Add(new JsonObject
                {
                    ["id"] = id, ["name"] = SafeName(() => component.GetCommandName(id)), ["answered"] = answered,
                    ["request"] = TdfModel.Name(req), ["decode_as"] = decodeAs == null ? null : TdfModel.Name(decodeAs),
                    ["response"] = TdfModel.Name(resp), ["handler"] = elsewhere ? "ZamboniCoreServer.UserSetGameListAsync" : m.DeclaringType.Name + "." + m.Name
                });
            }
            var notifications = new JsonArray();
            var notifEnum = NotificationEnum(type);
            if (notifEnum != null)
                foreach (var value in Enum.GetValues(notifEnum))
                {
                    var nid = Convert.ToUInt16(value);
                    var nname = value.ToString()!;
                    var ntype = component.GetNotificationType(nid);
                    var used = (sent.Contains(nname) || (nname.StartsWith("Notify") && sent.Contains(nname[6..]))) && ntype != typeof(NullStruct);
                    if (used) { Notifications.Add(ntype); Walk(ntype); }
                    notifications.Add(new JsonObject { ["id"] = nid, ["name"] = nname, ["type"] = TdfModel.Name(ntype), ["sent"] = used });
                }
            components.Add(new JsonObject
            {
                ["id"] = component.Id, ["name"] = component.Name, ["class"] = name, ["assembly"] = asm,
                ["commands"] = commands, ["notifications"] = notifications
            });
        }

        // Variables (game reports) carry types by TDF id: every id'd struct the server loads.
        foreach (var asm in new[] { "blazeserver", "ZamboniCommonComponents", "ZamboniUltimateTeam" })
        foreach (var t in Assembly.Load(asm).GetTypes().Where(t => TdfModel.TdfId(t) != 0).OrderBy(t => t.FullName))
        {
            VariableTargets.Add(t);
            Walk(t);
        }

        return new JsonObject
        {
            ["components"] = components,
            ["summary"] = Summary(commandsDeclared, commandsAnswered, sdkSourceRoots)
        };
    }

    private static string SafeName(Func<string> f) { try { return f(); } catch { return null; } }

    private static Type NotificationEnum(Type t)
    {
        for (var b = t; b != null; b = b.BaseType)
            if (b.IsGenericType && b.GetGenericTypeDefinition().Name.StartsWith("BlazeServerComponent"))
                return b.GetGenericArguments()[1];
        return null;
    }

    // Names the server code sends: NotifyXxxAsync helpers and Notification.Xxx / XxxNotification.Yyy
    // values handed to NotifyAsync directly (Messaging, Rooms).
    private static HashSet<string> SentNotificationNames(string root)
    {
        var names = new HashSet<string>();
        foreach (var file in Directory.EnumerateFiles(Path.Combine(root, "online", "blazeserver"), "*.cs", SearchOption.AllDirectories)
                     .Concat(Directory.EnumerateFiles(Path.Combine(root, "online", "zamboni", "ZamboniUltimateTeam"), "*.cs", SearchOption.AllDirectories)))
        {
            if (file.Contains(Path.DirectorySeparatorChar + "obj" + Path.DirectorySeparatorChar)) continue;
            var text = File.ReadAllText(file);
            foreach (Match m in Regex.Matches(text, @"Notify(\w+?)(?:Async)?\(")) names.Add(m.Groups[1].Value);
            foreach (Match m in Regex.Matches(text, @"Notification\.(\w+)")) names.Add(m.Groups[1].Value);
        }
        return names;
    }

    private void Walk(Type t)
    {
        if (t == null) return;
        if (t.IsEnum) { Enums.Add(t); return; }
        switch (TdfModel.Kind(t))
        {
            case TdfModel.K.Struct:
                if (!Closure.Add(t)) return;
                foreach (var (_, f) in TdfModel.Fields(t)) Walk(f.FieldType);
                break;
            case TdfModel.K.Union:
                if (!Closure.Add(t)) return;
                foreach (var (_, _, m) in TdfModel.UnionMembers(t)) Walk(m);
                break;
            case TdfModel.K.List: Walk(t.GetGenericArguments()[0]); break;
            case TdfModel.K.Map: foreach (var a in t.GetGenericArguments()) Walk(a); break;
        }
    }

    private JsonObject Summary(int declared, int answered, string[] sdkRoots)
    {
        var byAssembly = new JsonObject();
        foreach (var g in Closure.Concat(Enums).GroupBy(t => t.Assembly.GetName().Name).OrderBy(g => g.Key))
            byAssembly[g.Key!] = new JsonObject
            {
                ["structs"] = g.Count(t => TdfModel.Kind(t) == TdfModel.K.Struct),
                ["unions"] = g.Count(t => TdfModel.Kind(t) == TdfModel.K.Union),
                ["enums"] = g.Count(t => t.IsEnum),
                ["fields"] = g.Where(t => !t.IsEnum).Sum(t => TdfModel.Fields(t).Count)
            };
        var sdk = Assembly.Load("Blaze3SDK").GetTypes();
        var sdkTdf = sdk.Count(t => TdfModel.Kind(t) is TdfModel.K.Struct or TdfModel.K.Union);
        var usedSdk = Closure.Concat(Enums).Where(t => t.Assembly.GetName().Name == "Blaze3SDK").ToList();
        // Rough port size: lines of the BlazeSDK / ZamboniCommonComponents files named after the needed types.
        var files = sdkRoots.SelectMany(r => Directory.EnumerateFiles(r, "*.cs", SearchOption.AllDirectories))
            .Where(f => !f.Contains(Path.DirectorySeparatorChar + "obj" + Path.DirectorySeparatorChar))
            .GroupBy(Path.GetFileNameWithoutExtension).ToDictionary(g => g.Key, g => g.ToList());
        long neededLines = 0;
        foreach (var t in Closure.Concat(Enums).Where(t => t.Assembly.GetName().Name is "Blaze3SDK" or "ZamboniCommonComponents"))
            if (files.TryGetValue(t.Name, out var list))
                neededLines += list.Select(f => File.ReadAllText(f)).Where(s => s.Contains(" " + t.Name)).Select(s => s.Split('\n').Length).FirstOrDefault();
        return new JsonObject
        {
            ["commands_declared"] = declared, ["commands_answered"] = answered,
            ["request_types"] = Requests.Distinct().Count(), ["response_types"] = Responses.Distinct().Count(),
            ["notifications_sent"] = Notifications.Distinct().Count(),
            ["tdf_types_needed"] = Closure.Count, ["enums_needed"] = Enums.Count, ["variable_targets"] = VariableTargets.Count,
            ["by_assembly"] = byAssembly,
            ["blaze3sdk_tdf_types_total"] = sdkTdf, ["blaze3sdk_enums_total"] = sdk.Count(t => t.IsEnum),
            ["blaze3sdk_types_needed"] = usedSdk.Count,
            ["sdk_source_lines_of_needed_types"] = neededLines
        };
    }
}
