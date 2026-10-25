using BlazeCommon;
using ZamboniCommonComponents.Bases;
using ZamboniCommonComponents.Requests;
using ZamboniCommonComponents.Responses;
using ZamboniCommonComponents.Structs;

namespace Zamboni3.Components.Blaze;

// Main-menu scrolling ticker. ZamboniCommonComponents' version scrolls
// "Join Zamboni.gg/discord" and "NHL 12 Hockey Ultimate Team is LIVE!"; this
// one sends no messages, so the ticker stays empty.
internal class TickerComponent : OsdkTicker2ComponentBase.Server
{
    public override Task<RegisterResponse> RegisterArgsAsync(RegisterArgs request, BlazeRpcContext context)
    {
        return Task.FromResult(new RegisterResponse { mNumMessages = 0 });
    }

    public override Task<GetMessagesResponse> GetMessagesAsync(GetMessagesRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new GetMessagesResponse { mData = new List<TickerMessage>() });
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
