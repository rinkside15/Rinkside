using BlazeCommon;
using ZamboniCommonComponents.Bases;
using ZamboniCommonComponents.Requests;
using ZamboniCommonComponents.Responses;
using ZamboniCommonComponents.Structs;

namespace Zamboni3.Components.Blaze;

// The ticker along the bottom of the menus. ZamboniCommonComponents' version
// shows Zamboni's Discord and HUT news; this one shows TickerMessages from
// zamboni-config.yml.
internal class TickerComponent : OsdkTicker2ComponentBase.Server
{
    // First the update notice (Slots) when this server drains or the player's game is outdated:
    // new games are refused with an error that carries no text.
    private static List<string> Messages(BlazeRpcContext context)
    {
        var messages = Program.ZamboniConfig.TickerMessages.Where(m => !string.IsNullOrWhiteSpace(m)).ToList();
        if (Slots.Draining ||
            Slots.IsOutdated(ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)?.UserIdentification.mName))
            messages.Insert(0, Slots.UpdateMessage);
        return messages;
    }

    public override Task<RegisterResponse> RegisterArgsAsync(RegisterArgs request, BlazeRpcContext context)
    {
        return Task.FromResult(new RegisterResponse { mNumMessages = (uint)Messages(context).Count });
    }

    public override Task<GetMessagesResponse> GetMessagesAsync(GetMessagesRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new GetMessagesResponse
        {
            mData = Messages(context).Select(text => new TickerMessage
            {
                mData = new List<string> { text },
                mENDT = 10,
                mFilterIndex = 10,
                mBlazeId = 10,
                mPRIO = 10,
                mPROV = "RinkSide",
                mSTRT = 10,
                mType = TickerMessageType.TYPE_NEWS
            }).ToList()
        });
    }

    public override Task<TickerFilter> UpdateFiltersAsync(UpdateFiltersRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new TickerFilter
        {
            mBottom = request.mTickerFilter.mBottom,
            mTop = request.mTickerFilter.mTop
        });
    }
}
