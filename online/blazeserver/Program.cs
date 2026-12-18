using System.Net;
using System.Security.Cryptography.X509Certificates;
using Blaze3SDK;
using BlazeCommon;
using NLog;
using NLog.Layouts;
using Tdf;
using YamlDotNet.Serialization;
using YamlDotNet.Serialization.NamingConventions;
using Zamboni3.Components.Blaze;
using ZamboniCommonComponents;
using ZamboniCommonComponents.Structs.TdfTagged;
using ZamboniGameServerProvider;
using LogLevel = NLog.LogLevel;

namespace Zamboni3;

internal class Program
{
    public const string Name = "Zamboni3 rolling";
    // Xbox 360 clients reach the redirector on 42124 (PS3 used 42127).
    public const int RedirectorPort = 42124;

    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public static ZamboniConfig ZamboniConfig;
    public static Database Database;

    // Asked of an outside service only when CoreServerIp is auto: with an address set by hand
    // Blaze starts with no internet.
    // PublicationOnly: a failed lookup is tried again on the next use instead of cached for good.
    private static readonly Lazy<string> publicIp = new(() => new HttpClient { Timeout = TimeSpan.FromSeconds(10) }
        .GetStringAsync("https://checkip.amazonaws.com/").GetAwaiter().GetResult().Trim(), LazyThreadSafetyMode.PublicationOnly);
    public static string PublicIp => publicIp.Value;
    public static string GameServerIp;

    private static ZamboniCoreServer core;

    private static async Task Main(string[] args)
    {
        InitConfig();
        StartLogger();
        GameServerIp = ZamboniConfig.CoreServerIp.Equals("auto") ? PublicIp : ZamboniConfig.CoreServerIp;
        if (ZamboniConfig.RedirectorOnly)
        {
            Logger.Warn(Name + " started: redirector only");
            await StartRedirectorServer();
            return;
        }
        InitDatabase();
        // Game ids come from the shared database's sequence; without it each process counts from 1.
        if (!string.IsNullOrEmpty(ZamboniConfig.Slot) && !Database.isEnabled)
            Logger.Error("slot without a database: its game ids repeat the other slot's");

        var tasks = new List<Task>();

        _ = new GameServerCommunicator().Listen();
        // As a service (no console) there is nothing to read commands from.
        if (!Console.IsInputRedirected) tasks.Add(Task.Run(StartCommandListener));
        tasks.Add(StartCoreServer());
        tasks.Add(new Api().StartAsync());
        ResultForwarder.Start();
        Presence.Start();
        TelemetryForwarder.Start();
        if (ZamboniConfig.HostRedirectorInstance) tasks.Add(StartRedirectorServer());
        if (ZamboniConfig.StartLocalGameServerProvider)
        {
            GameServerProvider.PlayStarted += GameServerEvents.PlayStarted;
            // Relays in this process say which address an observer's hello came from.
            ZamboniDedicated.ObserverStream.Hello += Observers.NoteHello;
            var gameServerProvider = new GameServerProvider();
            Slots.RelaysAlive = () => gameServerProvider.Servers.Count;
            tasks.Add(gameServerProvider.Start());
        }
        Slots.DrainStarted += GameManager.EndSearches;
        if (!string.IsNullOrEmpty(ZamboniConfig.DrainFile)) Slots.WatchDrain(ZamboniConfig.DrainFile, ZamboniConfig.DrainMaxMinutes);

        if (ZamboniConfig.ProviderLink == ProviderLinkMode.NodeLink)
        {
            var nodeLink = new NodeLinkProvider(ZamboniConfig.NodeKeysFile);
            nodeLink.Server.Start(IPAddress.Parse(ZamboniConfig.ListenIp), ZamboniConfig.NodeLinkPort);
            GameServerCommunicator.Link = nodeLink;
        }

        await GameServerCommunicator.Link.ResetAllInstances([ZamboniConfig.TargetProtocol]);
        Logger.Warn(Name + " started");
        await Task.WhenAll(tasks);
    }

    private static void StartLogger()
    {
        var logLevel = LogLevel.FromString(ZamboniConfig.LogLevel);
        // No callsite: it walks the stack for every line.
        var layout = new SimpleLayout("[${longdate}][${logger:shortName=true}][${level:uppercase=true}]: ${scopeproperty:item=relay}${message:withexception=true}");
        LogManager.Setup().LoadConfiguration(builder =>
        {
            // At Info, BlazeUtils' line for every RPC request, reply and ping was most of the log.
            if (logLevel >= LogLevel.Info) builder.ForLogger("BlazeCommon.BlazeUtils").WriteToNil(LogLevel.Warn);
            builder.ForLogger().FilterMinLevel(logLevel)
                // Chat lines are never written down: drop the messaging
                // component's packet dumps (at Debug they contain the text).
                .FilterDynamicIgnore(e => e.LoggerName == "BlazeCommon.BlazeUtils" &&
                                          e.FormattedMessage.Contains("MessagingComponent"))
                .WriteToConsole(layout)
                // A slot or redirector beside another server on the host writes its own log.
                // 14 days: today's file and the 13 before it (by name, so a copied file's dates don't matter).
                .WriteToFile("logs/server-" + (ZamboniConfig.RedirectorOnly ? "redirector-" : ZamboniConfig.Slot is { Length: > 0 } slot ? slot + "-" : "") +
                             "${shortdate}.log", layout, maxArchiveFiles: 13)
                .WithAsync();
        });
    }

    private static async Task StartRedirectorServer()
    {
        X509Certificate cert = null;
        try
        {
            var certBytes = File.ReadAllBytes(ZamboniConfig.CertPath);
            cert = new X509Certificate2(certBytes, ZamboniConfig.CertPassword);
        }
        catch (Exception e)
        {
            Logger.Warn(e);
            Logger.Warn("Certificate failed to load, check config");
            Logger.Info("https://github.com/Aim4kill/Bug_OldProtoSSL");
        }

        var redirector = Blaze3.CreateBlazeServer("RedirectorServer", new IPEndPoint(IPAddress.Parse(ZamboniConfig.ListenIp), RedirectorPort), cert);
        redirector.AddComponent<RedirectorComponent>();
        await redirector.Start(-1).ConfigureAwait(false);
    }

    private static void InitConfig()
    {
        const string configFile = "zamboni-config.yml";
        var deserializer = new DeserializerBuilder()
            .WithNamingConvention(PascalCaseNamingConvention.Instance)
            .Build();
        var serializer = new SerializerBuilder()
            .WithNamingConvention(PascalCaseNamingConvention.Instance)
            .Build();

        if (!File.Exists(configFile))
        {
            ZamboniConfig = new ZamboniConfig();
            var yaml = serializer.Serialize(ZamboniConfig);

            var comments = "# CoreServerIp: 'auto' = automatically detect public IP or specify a manual IP address, where CoreServer is run on\n" +
                           "# CoreServerPort: Port for CoreServer to listen on. (Redirector server lives on " + RedirectorPort + ", clients request there)\n" +
                           "# LogLevel: Valid values: Trace, Debug, Info, Warn, Error, Fatal, Off.\n" +
                           "# DatabaseConnectionString: Connection string to PostgreSQL, for saving data. (Not required)\n" +
                           "# HostRedirectorInstance: Whether this program should host a Redirector instance\n" +
                           "# ApiServerIdentifier and ApiServerPort: identifier and port where status is\n" +
                           "# ZamboniTopology: PeerHosted(Requires QoS program running), Relayed(Preferred?), (Dedicated, borked on h2h currently), used to determine topology used for h2h games. OTP Will always use Dedicated \n" +
                           "# Config: Game specific string key value pairs inputted to client \n\n";

            File.WriteAllText(configFile, comments + yaml);
            Logger.Warn("Config file created: " + configFile);
            return;
        }

        var yamlText = File.ReadAllText(configFile);
        ZamboniConfig = deserializer.Deserialize<ZamboniConfig>(yamlText);
        Observers.ShareKey(ZamboniConfig);
    }

    private static void InitDatabase()
    {
        Database = new Database();
        Clubs.CreateTables();
        KnownUsers.CreateTable();
    }

    private static async Task StartCoreServer()
    {
        var tdfFactory = new TdfFactory();
        var tdfDecoder = tdfFactory.CreateDecoder(true);
        var config = new BlazeServerConfiguration("CoreServer", new IPEndPoint(IPAddress.Parse(ZamboniConfig.ListenIp), ZamboniConfig.CoreServerPort), tdfFactory.CreateEncoder(true), tdfDecoder);
        // A command that throws answers ERR_SYSTEM; say why in our log.
        config.OnError = (_, e) => Logger.Warn(e, "command failed");
        core = new ZamboniCoreServer(config);

        core.AddComponent<UtilComponent>();
        core.AddComponent<AuthenticationComponent>();
        core.AddComponent<UserSessionsComponent>();
        core.AddComponent<RoomsComponent>();
        core.AddComponent<MessagingComponent>();
        core.AddComponent<CensusDataComponent>();
        core.AddComponent<AssociationListsComponent>();
        core.AddComponent<ClubsComponent>();
        core.AddComponent<PlaygroupsComponent>();
        core.AddComponent<StatsComponent>();
        core.AddComponent<GameManager>();
        core.AddComponent<GameReportingComponent>();
        core.AddComponent<GameReportingLegacyComponent>();
        core.AddComponent<LeagueComponent>();

        core.AddComponent<SeasonalPlayComponent>();
        core.AddComponent<Components.Blaze.SportsSeasonsComponent>();  // HUT Online Seasons
        core.AddComponent<Components.Blaze.SportsCupsComponent>();
        core.AddComponent<Components.Blaze.OsdkTournamentsComponent>();
        core.AddComponent<NewsComponent>();
        core.AddComponent<SurveyComponent>();
        core.AddComponent<OSDKSettingsComponent>();
        core.AddComponent<OsdkOnlinePassComponent>();
        core.AddComponent<TickerComponent>();

        // Hockey Ultimate Team (UltimateTeamHost): needs the PostgreSQL database.
        if (!string.IsNullOrEmpty(ZamboniConfig.DatabaseConnectionString) && Database.isEnabled &&
            UltimateTeamHost.Start(ZamboniConfig.DatabaseConnectionString))
            core.AddComponent<ZamboniUltimateTeam.CardHouseComponent>();

        tdfFactory.RegisterTdfType(typeof(Report));
        tdfFactory.RegisterTdfType(typeof(ClubReportVersusGame));
        tdfFactory.RegisterTdfType(typeof(CustomPlayerReportVersusGame));
        tdfFactory.RegisterTdfType(typeof(ClubReportSoGame));
        tdfFactory.RegisterTdfType(typeof(CustomPlayerReportSoGame));
        tdfFactory.RegisterTdfType(typeof(ClubReportOtpGame));
        tdfFactory.RegisterTdfType(typeof(CustomPlayerReportOtpLeagueGame));

        // Every TDF type up front: TdfFactory registers a type on its first decode, and of two
        // requests of a new type decoded at once one loses that race and decodes empty (two
        // players signing in together: a request without its fields, ERR_SYSTEM).
        var registered = 0;
        foreach (var assembly in AppDomain.CurrentDomain.GetAssemblies())
        {
            Type[] types;
            try { types = assembly.GetTypes(); }
            catch (System.Reflection.ReflectionTypeLoadException e) { types = e.Types.Where(t => t != null).ToArray()!; }
            foreach (var type in types)
                if (type.IsDefined(typeof(TdfStruct), false) || type.BaseType == typeof(TdfUnion))
                    if (tdfFactory.RegisterTdfType(type)) registered++;
        }
        Logger.Info($"{registered} TDF types registered");

        await core.Start(-1).ConfigureAwait(false);
    }

    private static void StartCommandListener()
    {
        Logger.Info("Type 'help' or 'status'.");

        while (true)
        {
            var input = ReadLine.Read();
            if (string.IsNullOrWhiteSpace(input))
                continue;

            switch (input.Trim().ToLowerInvariant())
            {
                case "help":
                    Logger.Warn("Available commands: help, status");
                    break;

                case "status":
                    Logger.Info(Name);
                    Logger.Info("Server running on ip: " + GameServerIp);
                    Logger.Info("GameServerPort port: " + ZamboniConfig.CoreServerPort);
                    Logger.Info("Redirector port: " + RedirectorPort);
                    Logger.Info("Online Players: " + ServerManager.GetServerPlayers().Count);
                    foreach (var serverPlayer in ServerManager.GetServerPlayers().Values)
                        Logger.Info(
                            serverPlayer.UserIdentification.mName + " "
                                                                  + serverPlayer.UserIdentification.mAccountId + " "
                                                                  + serverPlayer.BlazeServerConnection.ProtoFireConnection.ID);
                    Logger.Info("Queued Total Players: " + ServerManager.GetQueuedPlayers().Count);
                    foreach (var queuedPlayer in ServerManager.GetQueuedPlayers().Values) Logger.Info(queuedPlayer.ServerPlayer.UserIdentification.mName);
                    Logger.Info("Server Games: " + ServerManager.GetServerGames().Count);
                    foreach (var serverGame in ServerManager.GetServerGames()) Logger.Info(serverGame);
                    break;


                default:
                    Logger.Info($"Unknown command: {input}");
                    break;
            }
        }
    }
}