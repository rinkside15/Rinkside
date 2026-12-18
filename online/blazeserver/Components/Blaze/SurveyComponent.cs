using BlazeCommon;
using ZamboniCommonComponents.Bases;
using ZamboniCommonComponents.Requests;
using ZamboniCommonComponents.Responses;
using ZamboniCommonComponents.Structs;

namespace Zamboni3.Components.Blaze;

// Web offers / surveys: ZamboniCommonComponents offers a placeholder survey
// ("SurveyTitle"), which the game opens as an empty full-screen panel after
// connecting. There are no surveys here.
internal class SurveyComponent : OsdkWebOfferSurveyComponentBase.Server
{
    public override Task<GetSurveyListResponse> GetSurveyListAsync(GetSurveyListArgs request, BlazeRpcContext context)
    {
        return Task.FromResult(new GetSurveyListResponse { mSurveyList = new List<Survey>() });
    }
}
