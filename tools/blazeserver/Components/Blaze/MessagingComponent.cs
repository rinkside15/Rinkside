using System.Collections.Concurrent;
using Blaze3SDK;
using Blaze3SDK.Blaze.Messaging;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;
using Tdf;
using Command = Blaze3SDK.Components.MessagingComponentBase.MessagingComponentCommand;
using Notification = Blaze3SDK.Components.MessagingComponentBase.MessagingComponentNotification;

namespace Zamboni3.Components.Blaze;

// Blaze messaging, for the game's in-game text chat. The game sends a line as
// sendMessage with a ClientMessage of type 'gcht' (text in attribute 0xFF02,
// target = its game); the server passes it to the other players of the
// sender's game as NotifyMessage. Messages to a playgroup (EASHL's club lobby)
// go to its members. Nothing is stored and the text is never
// logged (Program.StartLogger also drops messaging packets from the log).
//
// Written against BlazeServerComponent directly: the SDK's
// MessagingComponentBase.Server declares sendMessage without a request type,
// and its command table comes from reflection, so it can't be overridden with one.
internal class MessagingComponent : BlazeServerComponent<Command, Notification, Blaze3RpcError>
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public const uint ChatType = 0x67636874;  // 'gcht'
    public const uint ControlType = 0x7063746C;  // 'pctl', a club room's playgroup control message
    public const uint TextAttribute = 0xFF02;
    private const uint EchoFlag = 2;
    private const int MaxText = 200;
    private static readonly TimeSpan MinInterval = TimeSpan.FromMilliseconds(400);

    private static uint _nextId;
    private static readonly ConcurrentDictionary<long, DateTime> LastSent = new();

    public MessagingComponent() : base(MessagingComponentBase.Id, MessagingComponentBase.Name)
    {
    }

    [BlazeCommand((ushort)Command.sendMessage)]
    public virtual Task<SendMessageResponse> SendMessageAsync(ChatClientMessage request, BlazeRpcContext context)
    {
        var id = Interlocked.Increment(ref _nextId);
        var response = new SendMessageResponse { mMessageId = id, mMessageIds = new List<uint> { id } };
        var sender = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID);
        // What a message is and where it goes, never its text.
        Logger.Debug($"message: type {request.mType:X8} flags {request.mFlags:X} to {request.mTargetType.Component:X}/{request.mTargetType.Type} " +
                     $"[{string.Join(",", request.mTargetIds ?? new())}]");
        // A club room's control messages (lineup requests and the captain's answers; never chat)
        // are logged in full: a room that never finishes loading shows up here.
        if (request.mType == ControlType && sender != null)
            Logger.Info($"room control from {sender.UserIdentification.mName} to {request.mTargetType.Component:X}/{request.mTargetType.Type} " +
                        $"[{string.Join(",", request.mTargetIds ?? new())}]: " +
                        string.Join(" ", (request.mAttrMap ?? new()).Select(a => $"{a.Key:X}={a.Value}")));
        if (sender == null || request.mAttrMap == null) return Task.FromResult(response);
        var account = sender.UserIdentification.mAccountId;
        // Security fix 11: nothing an observer sends reaches anyone else; it gets its own echo.
        if (sender.Observer != null && (request.mFlags & EchoFlag) == 0) return Task.FromResult(response);
        // Vote kick (VoteKick.cs): for the server only, never passed on.
        if (request.mType == VoteKick.VoteType)
        {
            // A banned player calls no votes; a chat-muted one still may.
            if (sender.Observer == null && !Moderation.IsBanned(sender.UserIdentification.mName))
                VoteKick.Received(sender, request.mAttrMap.GetValueOrDefault(TextAttribute));
            return Task.FromResult(response);
        }
        // An admin's chat mute or ban (Moderation): the line goes to no one; the sender is told.
        if (request.mType == ChatType && Moderation.IsChatMuted(sender.UserIdentification.mName))
        {
            if (Moderation.ShouldNotify(account, sender.UserIdentification.mName))
                Notice(sender, Moderation.MutedNotice);
            return Task.FromResult(response);
        }

        // Who gets it: a playgroup's members (EASHL's club lobby: its chat and the 'pctl'
        // lineup messages the room's arbitrator answers), else the sender's game.
        List<ServerPlayer> to;
        if (sender.Observer != null)
            to = new List<ServerPlayer> { sender };
        else if (request.mTargetType.Component == PlaygroupsComponentBase.Id)
            to = (request.mTargetIds ?? new()).SelectMany(g => PlaygroupsComponent.PlayersOf(g)).ToList();
        // Users by their ids (UserSessions' user objects): a club's alerts to a player.
        else if (request.mTargetType.Component == UserSessionsBase.Id && request.mType != ChatType)
            to = (request.mTargetIds ?? new()).Select(id => ServerManager.GetServerPlayerByUserId((long)id))
                .Where(p => p != null).Select(p => p!).ToList();
        // A lobby room's chat (Community > Lobby): its members.
        else if (request.mTargetType.Component == RoomsComponentBase.Id)
            to = (request.mTargetIds ?? new()).SelectMany(r => RoomsComponent.PlayersOf(r)).ToList();
        else if (ServerManager.GetServerGame(sender) is { } game)
            to = game.ServerPlayers.Values.ToList();
        else
            return Task.FromResult(response);
        // The sender asks for its own copy (lobby messages are only acted on as they come back).
        if ((request.mFlags & EchoFlag) == 0) to.RemoveAll(p => p.UserIdentification.mAccountId == account);

        var payload = request;
        if (request.mType == ChatType)
        {
            if (!request.mAttrMap.TryGetValue(TextAttribute, out var text) || string.IsNullOrWhiteSpace(text))
                return Task.FromResult(response);
            // A little flood protection on chat: one line per 400 ms, 200 characters.
            var now = DateTime.UtcNow;
            if (LastSent.TryGetValue(account, out var last) && now - last < MinInterval)
                return Task.FromResult(response);
            LastSent[account] = now;
            payload.mAttrMap = new SortedDictionary<uint, string>(request.mAttrMap)
            {
                [TextAttribute] = text.Length > MaxText ? text[..MaxText] : text
            };
        }
        var message = new ChatServerMessage
        {
            mFlags = request.mFlags,
            mMessageId = id,
            mPayload = payload,
            mSource = new BlazeObjectId(account, 0x7802, 1),  // the sender's user
            mSourceName = sender.UserIdentification.mName,
            mTimestamp = (uint)DateTimeOffset.UtcNow.ToUnixTimeSeconds()
        };
        foreach (var player in to.DistinctBy(p => p.UserIdentification.mAccountId))
            _ = player.BlazeServerConnection.NotifyAsync(MessagingComponentBase.Id, (ushort)Notification.NotifyMessage, message, false);
        return Task.FromResult(response);
    }

    // A chat line from "RinkSide" to one player (the game shows it in the game room).
    public static void Notice(ServerPlayer to, string text)
    {
        var message = new ChatServerMessage
        {
            mMessageId = Interlocked.Increment(ref _nextId),
            mPayload = new ChatClientMessage
            {
                mType = ChatType,
                mAttrMap = new SortedDictionary<uint, string> { [TextAttribute] = text },
                mTargetIds = new List<ulong>()
            },
            mSource = new BlazeObjectId(0, 0x7802, 1),
            mSourceName = "RinkSide",
            mTimestamp = (uint)DateTimeOffset.UtcNow.ToUnixTimeSeconds()
        };
        _ = to.BlazeServerConnection.NotifyAsync(MessagingComponentBase.Id, (ushort)Notification.NotifyMessage, message, false);
    }

    [BlazeCommand((ushort)Command.fetchMessages)]
    public virtual Task<FetchMessageResponse> FetchMessagesAsync(FetchMessageRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new FetchMessageResponse());
    }

    public override Type GetCommandRequestType(Command command) =>
        command == Command.sendMessage ? typeof(ChatClientMessage) : MessagingComponentBase.GetCommandRequestType(command);

    public override Type GetCommandResponseType(Command command) =>
        command == Command.sendMessage ? typeof(SendMessageResponse) : MessagingComponentBase.GetCommandResponseType(command);

    public override Type GetCommandErrorResponseType(Command command) => MessagingComponentBase.GetCommandErrorResponseType(command);
    public override Type GetNotificationType(Notification notification) =>
        notification == Notification.NotifyMessage ? typeof(ChatServerMessage) : MessagingComponentBase.GetNotificationType(notification);
}
