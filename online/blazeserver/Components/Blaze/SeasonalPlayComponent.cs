using BlazeCommon;
using ZamboniCommonComponents;

namespace Zamboni3.Components.Blaze;

// OSDK seasonal play with the commands EASHL's Club Info and hub also ask for (6 and 9, not
// in the shared component): answered empty, which the game reads as nothing recorded yet,
// where an error stops the screen ("unable to retrieve content").
internal class SeasonalPlayComponent : OSDKSeasonalPlayComponent
{
    [BlazeCommand(6)]
    public Task<NullStruct> Command6Async(NullStruct request, BlazeRpcContext context) => Task.FromResult(new NullStruct());

    [BlazeCommand(9)]
    public Task<NullStruct> Command9Async(NullStruct request, BlazeRpcContext context) => Task.FromResult(new NullStruct());
}
