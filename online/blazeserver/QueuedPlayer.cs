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
        // Only a search by one of the group's members (they hold JoinGame): any search naming a group
        // used to pull its members out of their games.
        var group = startMatchmakingRequest.mGroupId.Id;
        var self = serverPlayer.UserIdentification.mAccountId;
        var members = group <= 0 ? new List<ServerPlayer>() : Components.Blaze.PlaygroupsComponent.PlayersOf((ulong)group);
        Companions = members.Any(p => p.UserIdentification.mAccountId == self)
            ? members.Where(p => p.UserIdentification.mAccountId != self).ToList()
            : new List<ServerPlayer>();
        ServerManager.AddQueuedPlayer(serverPlayer.UserIdentification.mAccountId, this);
    }

    public ServerPlayer ServerPlayer { get; }
    public uint MatchmakingSessionId { get; }
    public StartMatchmakingRequest StartMatchmakingRequest { get; }
    public List<ServerPlayer> Companions { get; }
    public int Size => 1 + Companions.Count;
}