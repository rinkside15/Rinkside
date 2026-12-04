using BlazeCommon;
using ZamboniCommonComponents.Bases;
using ZamboniCommonComponents.Requests;
using ZamboniCommonComponents.Responses;
using ZamboniCommonComponents.Structs;

namespace Zamboni3.Components.Blaze;

// The news panel the game shows after connecting (OSDK dynamic messaging).
// ZamboniCommonComponents' version advertises Zamboni's HUT as a marketplace
// link; this one shows the server's own text (NewsTitle / NewsText in
// zamboni-config.yml) as plain news with no link, or nothing when NewsText is empty.
internal class NewsComponent : OsdkDynamicMessagingComponentBase.Server
{
    // The game's DynamicMessageType values start at MARKETPLACE = 1 (its TDF enum table at
    // 0x820EB178: ... FEATURE = 4, NONE = 5); the shared enum starts at 0, so its NONE (4)
    // reached the game as FEATURE and the popup drew an empty, invisible link button.
    private const DynamicMessageType LinkNone = (DynamicMessageType)5;

    public override Task<DynamicConfigResponse> GetConfigAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new DynamicConfigResponse
        {
            mDataRequestDelaySeconds = 300,
            mErrorRetryDelaySeconds = 300,
            mMessageDelayIntervalSeconds = 10,
            mMaximumMessageCount = 1
        });
    }

    public override Task<MessageResponse> GetMessagesAsync(MessageRequest request, BlazeRpcContext context)
    {
        var config = Program.ZamboniConfig;
        var messages = new List<MessageItem>();
        if (request.mMode?.StartsWith("HUT_") == true)
        {
            // Ultimate Team (its hub, its store) shows its news with a link (its hint reads "undefined"
            // without one): the card store.
            messages.Add(new MessageItem
            {
                mFormat = DynamicMessageFormat.DYNAMICMESSAGE_FORMAT_PLAINTEXT,
                mLinkType = DynamicMessageType.DYNAMICMESSAGE_TYPE_MARKETPLACE,
                mLinkData = "STORE",
                mLinkHint = "Open the Store",
                mMessageId = 2,
                mTitle = config.NewsTitle,
                mText = new List<MessagePart> { new MessagePart { mData = config.HutNewsText, mDuration = 100 } }
            });
        }
        else if (!string.IsNullOrWhiteSpace(config.NewsText))
        {
            messages.Add(new MessageItem
            {
                mFormat = DynamicMessageFormat.DYNAMICMESSAGE_FORMAT_PLAINTEXT,
                mLinkType = LinkNone,
                mLinkData = "",
                mLinkHint = "",
                mMessageId = 1,
                mTitle = config.NewsTitle,
                mText = new List<MessagePart> { new MessagePart { mData = config.NewsText, mDuration = 100 } }
            });
        }

        return Task.FromResult(new MessageResponse
        {
            mDynamicMessageEnum = DynamicMessageEnum.DYNAMICMESSAGE_ENUM_SUCCESS,
            mMessagesList = messages
        });
    }
}
