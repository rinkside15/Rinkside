namespace Zamboni3;

public class GameServerProviderConfig
{
    public string Ip { get; set; } = "";
    public ushort PingSitePort { get; set; } = 17502;
    public ushort ZProtocolPort { get; set; } = 3737;
    
    public string ResolveIp()
    {
        // "auto" follows CoreServerIp, so a LAN or loopback server stays local.
        return Ip.ToLower().Equals("auto") ? Program.GameServerIp : Ip;
    }
}