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
// sender's game as NotifyMessage. Nothing is stored and the text is never
// logged (Program.StartLogger also drops messaging packets from the log).
//
// Written against BlazeServerComponent directly: the SDK's
// MessagingComponentBase.Server declares sendMessage without a request type,
// and its command table comes from reflection, so it can't be overridden with one.
internal class MessagingComponent : BlazeServerComponent<Command, Notification, Blaze3RpcError>
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public const uint ChatType = 0x67636874;  // 'gcht'
    public const uint TextAttribute = 0xFF02;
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
        if (sender == null || request.mType != ChatType || request.mAttrMap == null ||
            !request.mAttrMap.TryGetValue(TextAttribute, out var text) || string.IsNullOrWhiteSpace(text))
            return Task.FromResult(response);

        // A little flood protection: one line per 400 ms, 200 characters.
        var now = DateTime.UtcNow;
        var account = sender.UserIdentification.mAccountId;
        if (LastSent.TryGetValue(account, out var last) && now - last < MinInterval)
            return Task.FromResult(response);
        LastSent[account] = now;

        var game = ServerManager.GetServerGame(sender);
        if (game == null) return Task.FromResult(response);
        var payload = request;
        payload.mAttrMap = new SortedDictionary<uint, string>(request.mAttrMap)
        {
            [TextAttribute] = text.Length > MaxText ? text[..MaxText] : text
        };
        var message = new ChatServerMessage
        {
            mMessageId = id,
            mPayload = payload,
            mSource = new BlazeObjectId(account, 0x7802, 1),  // the sender's user
            mSourceName = sender.UserIdentification.mName,
            mTimestamp = (uint)DateTimeOffset.UtcNow.ToUnixTimeSeconds()
        };
        var delivered = 0;
        foreach (var player in game.ServerPlayers.Values)
        {
            if (player.UserIdentification.mAccountId == account) continue;
            _ = player.BlazeServerConnection.NotifyAsync(MessagingComponentBase.Id, (ushort)Notification.NotifyMessage, message, false);
            ++delivered;
        }
        Logger.Info($"chat: {sender.UserIdentification.mName} -> {delivered} player(s)");
        return Task.FromResult(response);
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
