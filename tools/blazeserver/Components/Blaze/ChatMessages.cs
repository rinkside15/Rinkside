using Tdf;

namespace Zamboni3.Components.Blaze;

// The game's ClientMessage, from its own TDF member table (guest 0x82327EE0):
// ATTR, FLAG, STAT, TAG, TIDS, TTYP, TYPE - the target is an object type (TTYP)
// plus a list of ids (TIDS). The SDK's Blaze3 ClientMessage has a TARG
// BlazeObjectId instead, which the game neither sends nor accepts: a message
// re-encoded with it arrives with an empty payload.
[TdfStruct]
public struct ChatClientMessage
{
    [TdfMember("ATTR")]
    public SortedDictionary<uint, string> mAttrMap;

    [TdfMember("FLAG")]
    public uint mFlags;

    [TdfMember("STAT")]
    public uint mStatus;

    [TdfMember("TAG")]
    public uint mTag;

    [TdfMember("TIDS")]
    public List<ulong> mTargetIds;

    [TdfMember("TTYP")]
    public BlazeObjectType mTargetType;

    [TdfMember("TYPE")]
    public uint mType;
}

[TdfStruct]
public struct ChatServerMessage
{
    [TdfMember("FLAG")]
    public uint mFlags;

    [TdfMember("MGID")]
    public uint mMessageId;

    [TdfMember("PYLD")]
    public ChatClientMessage mPayload;

    [TdfMember("SRCE")]
    public BlazeObjectId mSource;

    [TdfMember("NAME")]
    public string mSourceName;

    [TdfMember("TIME")]
    public uint mTimestamp;
}
