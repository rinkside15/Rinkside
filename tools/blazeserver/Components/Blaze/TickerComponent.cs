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
    private static List<string> Messages() =>
        Program.ZamboniConfig.TickerMessages.Where(m => !string.IsNullOrWhiteSpace(m)).ToList();

    public override Task<RegisterResponse> RegisterArgsAsync(RegisterArgs request, BlazeRpcContext context)
    {
        return Task.FromResult(new RegisterResponse { mNumMessages = (uint)Messages().Count });
    }

    public override Task<GetMessagesResponse> GetMessagesAsync(GetMessagesRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new GetMessagesResponse
        {
            mData = Messages().Select(text => new TickerMessage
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
