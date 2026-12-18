using YamlDotNet.Serialization;
using ZamboniUltimateTeam.Structs;

namespace ZamboniUltimateTeam.Config
{
    public class Pack
    {
        public int PackId { get; set; }
        public int PackStoreId { get; set; }
        public int CoinCost { get; set; }
        public int Attributes { get; set; }
        public int Availability { get; set; }
        public long StartDate { get; set; }
        public long EndDate { get; set; }
        public int Quantity { get; set; }
        public int SaleType { get; set; }
        public int State { get; set; }
        // What the store shows (NHL Legacy's store takes them from the server).
        public string Name { get; set; } = "";
        public string Description { get; set; } = "";
        public int Folder { get; set; } = 1;
        public int Category { get; set; }
        public int ArtId { get; set; }
        public int Premium { get; set; }

        public Loot Loot { get; set; } = new();

        [YamlIgnore] 
        public PackType PackType => (PackType)PackId;
        
        [YamlIgnore]
        public StorePackTypeData StorePackTypeData => new()
        {
            // NHL Legacy buys a pack by this id (createPack's PTYP). Ids of its own packs show
            // its names for them (and some no pack): the store's ids are past them.
            mId = (StorePackId)PackStoreId,
            mCoinCost = CoinCost,
            mAttributes = (StorePackAttribute)Attributes,
            mAvailability = (StorePackAvailability)Availability,
            mStartDate = (uint)StartDate,
            mEndDate = (uint)EndDate,
            mQuantity = Quantity,
            mSaleType = (StoreSaleType)SaleType,
            mState = (StorePackState)State,
            mName = Name,
            mDescription = Description,
            mDescriptionExtra = "",
            mDimensions = "",
            mFolder = (byte)Folder,
            mCategory = (byte)Category,
            mArtId = (ushort)ArtId,
            mAssetId = (uint)ArtId,
            mPackId = (short)PackStoreId,
            mPackTypeId = (short)PackId,
            mPremium = (byte)Premium,
            // No jumbo version of any pack: the purchase popup then offers the coin price
            // alone (with 0 it added a "1,500 Coins ( )" jumbo row to every pack).
            mJumboPackId = -1,
        };
    }
}