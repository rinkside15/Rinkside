using System.Collections.Concurrent;
using System.Text;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
using BlazeCommon;
using Zamboni3.Components.Blaze;
using ZProtocol;

namespace Zamboni3;

public class ServerGame
{
    public ConcurrentDictionary<long, ServerPlayer> ServerPlayers { get; } = new();
    public ReplicatedGameData ReplicatedGameData { get; set; }
    public ConcurrentDictionary<long, ReplicatedGamePlayer> ReplicatedGamePlayers { get; set; } = new();
    private ZamboniTopology ZamboniTopology { get; set; }
    // When the game last entered IN_GAME (null outside play): a player leaving
    // during play is reported as a forfeit (ResultForwarder.Forfeit).
    public DateTime? InGameSince { get; set; }

    public static async Task<ServerGame> CreateAsync(ServerPlayer creator, CreateGameRequest request, ZamboniTopology zamboniTopology)
    {
        var game = new ServerGame(creator, request, zamboniTopology);
        if (zamboniTopology == ZamboniTopology.PeerHosted) return game;

        var reserveResponse = await GameServerCommunicator.ReserveInstance(creator, new ReserveInstanceCommand(new ReserveRequest(game.ReplicatedGameData.mGameId, Guid.Parse(game.ReplicatedGameData.mUUID), zamboniTopology, request.mGameProtocolVersionString, request.mSlotCapacities[0] + request.mSlotCapacities[1], Program.ZamboniConfig.CoreServerZProtocolPort)));

        var updated = game.ReplicatedGameData;
        if (reserveResponse is not null)
        {
            updated.mHostNetworkAddressList = new List<NetworkAddress>
            {
                new NetworkAddress
                {
                    IpAddress = new IpAddress
                    {
                        mIp = Util.GetIPAddressAsUInt(reserveResponse.GameInstanceInfo.Host),
                        mPort = reserveResponse.GameInstanceInfo.Port
                    },
                }
            };

            if (zamboniTopology == ZamboniTopology.Dedicated)
            {
                updated.mAdminPlayerList = new List<long>
                {
                    123, creator.UserIdentification.mBlazeId
                };
                updated.mTopologyHostInfo = new HostInfo
                {
                    mPlayerId = 123,
                    mSlotId = Byte.MaxValue
                };
                updated.mTopologyHostSessionId = 123;
                updated.mGameState = GameState.PRE_GAME;
            }
        }
        else
        {
            game.ZamboniTopology = ZamboniTopology.PeerHosted;
        }

        game.ReplicatedGameData = updated;
        return game;
    }

    public static async Task<ServerGame> CreateAsync(ServerPlayer creator, StartMatchmakingRequest request, ZamboniTopology zamboniTopology)
    {
        return await CreateAsync(creator, new CreateGameRequest
        {
            mEntryCriteriaMap = request.mEntryCriteriaMap,
            mGameAttribs = ToStringDictionary(request.mCriteriaData),
            mGameEntryType = request.mGameEntryType,
            mGameProtocolVersionString = request.mGameProtocolVersionString,
            mGameSettings = request.mGameSettings,
            mHostNetworkAddressList = new List<NetworkAddress>(),
            mIgnoreEntryCriteriaWithInvite = request.mIgnoreEntryCriteriaWithInvite,
            mJoiningSlotType = SlotType.SLOT_PUBLIC,
            mMaxPlayerCapacity = request.mMaxPlayerCapacity,
            mMeshAttribs = new SortedDictionary<string, string>(),
            mNetworkTopology = ToBlazeNetworkTopology(zamboniTopology),
            mPresenceMode = PresenceMode.PRESENCE_MODE_STANDARD,
            mQueueCapacity = 0,
            mSlotCapacities = new List<ushort>()
            {
                0, 2
            },
            mVoipNetwork = VoipTopology.VOIP_DISABLED
        }, zamboniTopology);
    }


    private static GameNetworkTopology ToBlazeNetworkTopology(ZamboniTopology zamboniTopology)
    {
        switch (zamboniTopology)
        {
            case ZamboniTopology.PeerHosted:
            case ZamboniTopology.Relayed:
                return GameNetworkTopology.CLIENT_SERVER_PEER_HOSTED;
            case ZamboniTopology.Dedicated:
                return GameNetworkTopology.CLIENT_SERVER_DEDICATED;
            default:
                throw new ArgumentOutOfRangeException(nameof(zamboniTopology), zamboniTopology, null);
        }
    }

    private static byte HostSlot(ZamboniTopology topology) => topology == ZamboniTopology.PeerHosted ? (byte)0 : (byte)1;

    private ServerGame(ServerPlayer host, CreateGameRequest request, ZamboniTopology zamboniTopology)
    {
        var gameId = Program.Database.GetNextGameId();

        ReplicatedGameData = new ReplicatedGameData
        {
            mAdminPlayerList = new List<long>
            {
                host.UserIdentification.mAccountId
            },
            mEntryCriteriaMap = request.mEntryCriteriaMap,
            mGameAttribs = request.mGameAttribs,
            mGameId = gameId,
            mGameName = "game" + gameId,
            mGameProtocolVersionHash = GetGameProtocolVersionHash(request.mGameProtocolVersionString),
            mGameProtocolVersionString = request.mGameProtocolVersionString,
            mGameReportingId = gameId,
            mGameSettings = request.mGameSettings,
            mGameState = GameState.INITIALIZING,
            mGameTypeName = request.mGameTypeName,
            // Peer hosted: clients connect to the host's own address.
            mHostNetworkAddressList = zamboniTopology == ZamboniTopology.PeerHosted && host.ExtendedData.mAddress != null
                ? new List<NetworkAddress> { host.ExtendedData.mAddress }
                : new List<NetworkAddress>(),
            mIgnoreEntryCriteriaWithInvite = request.mIgnoreEntryCriteriaWithInvite,
            mMaxPlayerCapacity = (ushort)(request.mSlotCapacities[0] + request.mSlotCapacities[1]),
            mMeshAttribs = request.mMeshAttribs,
            mNetworkQosData = host.ExtendedData.mQosData,
            mNetworkTopology = ToBlazeNetworkTopology(zamboniTopology),
            mPingSiteAlias = host.ExtendedData.mBestPingSiteAlias,
            // The host joins first, so it sits in slot 0; clients pick the host
            // by this slot, and slot 1 made the joiner act as host.
            mPlatformHostInfo = new HostInfo
            {
                mPlayerId = host.UserIdentification.mBlazeId,
                mSlotId = HostSlot(zamboniTopology)
            },
            mPresenceMode = request.mPresenceMode,
            mQueueCapacity = 3,
            mServerNotResetable = request.mServerNotResetable,
            mSharedSeed = (uint)gameId,
            mSlotCapacities = request.mSlotCapacities,
            mTeamCapacity = default,
            mTeamIds = request.mTeamIds,
            mTopologyHostInfo = new HostInfo
            {
                mPlayerId = host.UserIdentification.mAccountId,
                mSlotId = HostSlot(zamboniTopology)
            },
            mTopologyHostSessionId = (ulong)host.UserIdentification.mAccountId,
            mUUID = Guid.NewGuid().ToString(),
            mVoipNetwork = VoipTopology.VOIP_DISABLED,
            mXnetNonce = new byte[]
            {
            },
            mXnetSession = new byte[]
            {
            },
        };
        ZamboniTopology = zamboniTopology;
        ServerManager.AddServerGame(gameId, this);
    }

    // How a player came to the game, which the client checks against what it
    // asked for: a matchmaking result only completes a matchmaking session, and
    // a game made with createGame/joinGame needs the matching dataless context.
    public static GameSetupReason CreatedReason() => new() { DatalessSetupContext = new DatalessSetupContext { mSetupContext = DatalessContext.CREATE_GAME_SETUP_CONTEXT } };
    public static GameSetupReason JoinedReason() => new() { DatalessSetupContext = new DatalessSetupContext { mSetupContext = DatalessContext.JOIN_GAME_SETUP_CONTEXT } };

    public static GameSetupReason MatchmakingReason(uint sessionId, MatchmakingResult result) => new()
    {
        MatchmakingSetupContext = new MatchmakingSetupContext
        {
            mFitScore = 10,
            mMatchmakingResult = result,
            mMaxPossibleFitScore = 10,
            mSessionId = sessionId,
            mUserSessionId = 0
        }
    };

    public async Task AddGameParticipant(ServerPlayer serverPlayer, GameSetupReason setupReason)
    {
        // Complete the bounded lookup before reserving a slot. The label is
        // published in both setup and player-joining notifications, never in identity.
        RankedPlayerDisplay.Display? rankedDisplay = null;
        if (ReplicatedGameData.mGameSettings.HasFlag(GameSettings.Ranked) &&
            ReplicatedGameData.mGameAttribs.TryGetValue("OSDK_gameMode", out var mode) && mode == "1")
            rankedDisplay = await RankedPlayerDisplay.FetchAsync(
                Program.ZamboniConfig.MatchServerUrl, serverPlayer.UserIdentification.mName);

        ServerPlayers.TryAdd(serverPlayer.UserIdentification.mAccountId, serverPlayer);
        ReplicatedGamePlayer replicatedGamePlayer;
        switch (ZamboniTopology)
        {
            case ZamboniTopology.PeerHosted:
                replicatedGamePlayer = serverPlayer.ToReplicatedGamePlayer(FirstFreeSlotId(), ReplicatedGameData.mGameId, false);
                break;
            case ZamboniTopology.Relayed:
                replicatedGamePlayer = serverPlayer.ToReplicatedGamePlayer(FirstFreeSlotId(), ReplicatedGameData.mGameId, false, new NetworkAddress
                {
                    IpAddress = new IpAddress
                    {
                        mIp = ReplicatedGameData.mHostNetworkAddressList[0].IpAddress.Value.mIp,
                        mPort = ReplicatedGameData.mHostNetworkAddressList[0].IpAddress.Value.mPort,
                    },
                });
                break;
            case ZamboniTopology.Dedicated:
                replicatedGamePlayer = serverPlayer.ToReplicatedGamePlayer(FirstFreeSlotId(), ReplicatedGameData.mGameId, true);
                break;
            default:
                throw new ArgumentOutOfRangeException();
        }

        rankedDisplay?.ApplyTo(replicatedGamePlayer.mPlayerAttribs);

        ReplicatedGamePlayers.TryAdd(serverPlayer.UserIdentification.mAccountId, replicatedGamePlayer);

        if (ZamboniTopology.Equals(ZamboniTopology.Relayed) || ZamboniTopology.Equals(ZamboniTopology.Dedicated))
        {
            var response = await GameServerCommunicator.InformPlayerJoining(this, serverPlayer);
            if (response.Status == Status.Error) throw new BlazeRpcException(Blaze3RpcError.GAMEMANAGER_ERR_GAME_FULL);
        }

        if (ZamboniTopology == ZamboniTopology.Dedicated && ServerPlayers.Count == 1)
        {
            GameManagerBase.Server.NotifyGameSetupAsync(serverPlayer.BlazeServerConnection, new NotifyGameSetup
            {
                mGameData = ReplicatedGameData,
                mGameRoster = ReplicatedGamePlayers.Values.ToList(),
                mGameSetupReason = new GameSetupReason
                {
                    ResetDedicatedServerSetupContext = new ResetDedicatedServerSetupContext(),
                }
            }, true);
        }
        else
        {
            GameManagerBase.Server.NotifyGameSetupAsync(serverPlayer.BlazeServerConnection, new NotifyGameSetup
            {
                mGameData = ReplicatedGameData,
                mGameRoster = ReplicatedGamePlayers.Values.ToList(),
                mGameSetupReason = setupReason
            }, true);
        }

        ServerPlayers.Values.ToList().Where(par => par.UserIdentification.mAccountId != serverPlayer.UserIdentification.mAccountId).ToList().ForEach(participant => GameManagerBase.Server.NotifyPlayerJoiningAsync(participant.BlazeServerConnection, new NotifyPlayerJoining
        {
            mGameId = ReplicatedGameData.mGameId,
            mJoiningPlayer = replicatedGamePlayer
        }, true));

        if (rankedDisplay != null)
        {
            BaseLabels[serverPlayer.UserIdentification.mAccountId] = rankedDisplay.Label;
            await AddHeadToHead();
        }
    }

    // Ranked labels as fetched, before any head-to-head suffix.
    private ConcurrentDictionary<long, string> BaseLabels { get; } = new();

    // With both ranked players in, each label gets their record against the other
    // ("H2H 7-4"), and every participant is told about the changed attributes.
    private async Task AddHeadToHead()
    {
        var players = ServerPlayers.Values.Where(p => BaseLabels.ContainsKey(p.UserIdentification.mAccountId)).ToList();
        if (players.Count != 2) return;
        for (var i = 0; i < 2; ++i)
        {
            var me = players[i];
            var other = players[1 - i];
            var record = await RankedPlayerDisplay.FetchHeadToHeadAsync(Program.ZamboniConfig.MatchServerUrl,
                me.UserIdentification.mName, other.UserIdentification.mName);
            var id = me.UserIdentification.mAccountId;
            if (record == null || record.Games == 0 || !ReplicatedGamePlayers.TryGetValue(id, out var replicated)) continue;
            replicated.mPlayerAttribs[RankedPlayerDisplay.Attribute] = BaseLabels[id] + record.Suffix;
            ReplicatedGamePlayers[id] = replicated;
            foreach (var participant in ServerPlayers.Values)
                GameManagerBase.Server.NotifyPlayerAttribChangeAsync(participant.BlazeServerConnection, new NotifyPlayerAttribChange
                {
                    mGameId = ReplicatedGameData.mGameId,
                    mPlayerAttribs = replicated.mPlayerAttribs,
                    mPlayerId = replicated.mPlayerId
                });
        }
    }

    private byte FirstFreeSlotId()
    {
        var usedSlots = ReplicatedGamePlayers.Values.Select(p => p.mSlotId).ToHashSet();
        int capacity = ReplicatedGameData.mSlotCapacities.Sum(x => x);

        for (int i = 0; i < capacity; i++)
        {
            if (!usedSlots.Contains((byte)i))
            {
                return (byte)i;
            }
        }

        throw new BlazeRpcException(Blaze3RpcError.GAMEMANAGER_ERR_GAME_FULL);
    }

    public bool HasSpaceForPlayer()
    {
        return ReplicatedGameData.mSlotCapacities.Sum(x => x) > ReplicatedGamePlayers.Count;
    }

    public void RemoveGameParticipant(ServerPlayer leaver, PlayerRemovedReason reason)
    {
        if (InGameSince is DateTime since && ServerPlayers.Count == 2 &&
            ServerPlayers.ContainsKey(leaver.UserIdentification.mAccountId))
        {
            var opponent = ServerPlayers.Values.First(p => p.UserIdentification.mAccountId != leaver.UserIdentification.mAccountId);
            ResultForwarder.Forfeit(this, leaver.UserIdentification.mName, opponent.UserIdentification.mName,
                                    (DateTime.UtcNow - since).TotalSeconds);
            InGameSince = null;  // the remaining player leaving afterwards is not a second forfeit
        }

        ServerPlayers.Values.ToList().ForEach(participant => GameManagerBase.Server.NotifyPlayerRemovedAsync(participant.BlazeServerConnection, new NotifyPlayerRemoved
        {
            mPlayerRemovedTitleContext = 0,
            mGameId = ReplicatedGameData.mGameId,
            mPlayerId = leaver.UserIdentification.mBlazeId,
            mPlayerRemovedReason = reason
        }));

        ServerPlayers.TryRemove(leaver.UserIdentification.mAccountId, out _);
        ReplicatedGamePlayers.Remove(leaver.UserIdentification.mAccountId, out _);

        if (ZamboniTopology == ZamboniTopology.Dedicated && ReplicatedGameData.mGameState == GameState.IN_GAME && !ServerPlayers.IsEmpty)
        {
            return;
        }

        if (ServerPlayers.IsEmpty || leaver.UserIdentification.mBlazeId == ReplicatedGameData.mPlatformHostInfo.mPlayerId)
        {
            RemoveGame();
        }
    }

    private void RemoveGame()
    {
        GameManager.StaleGames.Enqueue(ReplicatedGameData.mGameId);

        while (GameManager.StaleGames.Count > 20)
        {
            GameManager.StaleGames.TryDequeue(out _);
        }

        _ = GameServerCommunicator.DestroyInstance(this);

        ServerPlayers.Values.ToList().ForEach(participant => GameManagerBase.Server.NotifyGameRemovedAsync(participant.BlazeServerConnection, new NotifyGameRemoved()
        {
            mGameId = ReplicatedGameData.mGameId,
            mDestructionReason = GameDestructionReason.SYS_GAME_ENDING
        }));

        ServerPlayers.Values.ToList().ForEach(participant => GameManagerBase.Server.NotifyPlayerRemovedAsync(participant.BlazeServerConnection, new NotifyPlayerRemoved
        {
            mGameId = ReplicatedGameData.mGameId,
            mPlayerId = participant.UserIdentification.mBlazeId,
            mPlayerRemovedReason = PlayerRemovedReason.GAME_DESTROYED,
            mPlayerRemovedTitleContext = 0
        }));

        ServerManager.RemoveServerGame(ReplicatedGameData.mGameId);
    }

    private static SortedDictionary<string, string> ToStringDictionary(MatchmakingCriteriaData matchmakingCriteriaData)
    {
        SortedDictionary<string, string> returningList = new();
        foreach (var variable in matchmakingCriteriaData.mGenericRulePrefsList)
        {
            returningList.Add(variable.mRuleName, variable.mDesiredValues[0]);
        }

        return returningList;
    }

    public static ulong GetGameProtocolVersionHash(string protocolVersion)
    {
        protocolVersion ??= string.Empty;
        //FNV1 HASH - the same hashing logic is used in ea blaze for game protocol versions
        var buf = Encoding.UTF8.GetBytes(protocolVersion);
        var hash = 2166136261UL;
        foreach (var c in buf)
            hash = (hash * 16777619) ^ c;
        return hash;
    }

    public override string ToString()
    {
        return "Players: " +
               string.Join(", ", ServerPlayers.Values.Select(serverPlayer => serverPlayer.UserIdentification.mName)) +
               " gameId:" + ReplicatedGameData.mGameId +
               " state: " + ReplicatedGameData.mGameState +
               " OSDK_gameMode: " + ReplicatedGameData.mGameAttribs["OSDK_gameMode"] +
               " ZamboniTopology: " + ZamboniTopology;
    }
}