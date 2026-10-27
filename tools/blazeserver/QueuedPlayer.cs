using Blaze3SDK.Blaze.GameManager;

namespace Zamboni3;

public class QueuedPlayer
{
    private static uint _nextId = 1;

    public QueuedPlayer(ServerPlayer serverPlayer, StartMatchmakingRequest startMatchmakingRequest)
    {
        ServerPlayer = serverPlayer;
        MatchmakingSessionId = _nextId++;
        StartMatchmakingRequest = startMatchmakingRequest;
        // A search made for a group (an EASHL club's lobby, BTPL) brings the group along.
        var group = startMatchmakingRequest.mGroupId.Id;
        Companions = group <= 0 ? new List<ServerPlayer>() :
            Components.Blaze.PlaygroupsComponent.PlayersOf((ulong)group)
                .Where(p => p.UserIdentification.mAccountId != serverPlayer.UserIdentification.mAccountId).ToList();
        ServerManager.AddQueuedPlayer(serverPlayer.UserIdentification.mAccountId, this);
    }

    public ServerPlayer ServerPlayer { get; }
    public uint MatchmakingSessionId { get; }
    public StartMatchmakingRequest StartMatchmakingRequest { get; }
    public List<ServerPlayer> Companions { get; }
    public int Size => 1 + Companions.Count;
}