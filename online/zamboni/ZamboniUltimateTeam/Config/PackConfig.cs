namespace ZamboniUltimateTeam.Config
{
    public class PackConfig
    {
        public List<Folder> Folders { get; set; } = new() { new Folder() };
        public List<Pack> Packs { get; set; } = new();
    }

    // A tab of the store.
    public class Folder
    {
        public int Id { get; set; } = 1;
        public string Name { get; set; } = "Packs";
        public string Description { get; set; } = "";
    }
}