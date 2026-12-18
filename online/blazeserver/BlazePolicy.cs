#nullable enable
using System.Collections.Generic;
using System.Linq;

namespace Zamboni3;

// Who may make the GameManager calls that change a game (security fix 1). A rule answers null
// when the call is allowed, else why not (logged). Ids are account ids, which equal Blaze ids.
// privileged: an admin of the game, or its topology or platform host.
public static class BlazePolicy
{
    // Settings, state and the Xbox session belong to the game's host and admins.
    public static string? HostOnly(bool member, bool privileged) =>
        !member ? "not-member" : !privileged ? "not-admin" : null;

    // Leaving needs membership too: a stranger could otherwise make any game broadcast removals.
    // Removing someone else is a kick.
    public static string? RemovePlayer(long sender, long target, bool member, bool privileged) =>
        sender == target ? (member ? null : "not-member") : HostOnly(member, privileged);

    // A member sets its own player attributes; another player's are the host's or an admin's.
    public static string? PlayerAttributes(long sender, long target, bool member, bool privileged) =>
        RemovePlayer(sender, target, member, privileged);

    // An admin of the game, or its topology or platform host.
    public static bool Privileged(long id, IEnumerable<long>? admins, long topologyHost, long platformHost) =>
        admins?.Contains(id) == true || id == topologyHost || id == platformHost;

    // Telemetry field from a creator-controlled attribute: digits only, so it cannot forge log lines.
    public static string DigitsOnly(string? value) =>
        value == null || value.Length > 4 || !value.All(char.IsAsciiDigit) ? "?" : value;

    // A member reports its own connections. That another player dropped is taken only from the
    // topology host, which holds every connection, or about the host, whose loss ends a peer
    // game for everyone. Any member could otherwise remove any other.
    public static string? MeshReport(long sender, long target, long topologyHost, bool member, bool disconnected) =>
        !member ? "not-member"
        : disconnected && target != sender && sender != topologyHost && target != topologyHost ? "not-host" : null;

    // Observers (referee and spectator copies) sign in as '@' names, which the game leaves out
    // of its setup lists; a player under one would be in the relay mask but on no copy's list,
    // and its inputs (game index -1) crash the copies (security fix 13).
    public static bool IsReservedName(string name) => name.StartsWith('@');
}
