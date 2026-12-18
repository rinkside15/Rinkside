"""The texts of the spectating front end (online/client/spectating/spectate_ui_assets.inc, documentation/online/spectate-ui.md).

The patched movies ask the game's localizer for these keys (ltxt, the menus' item names,
popup messages). tools/content/roster_default.py writes them into every text database
(<game>/_mods/fe/loc/nhl_*.db) with the menu patches' other texts. Only English exists:
every language gets the English text. A text needing a byte the file's Huffman tree
cannot encode is left out of that file (the key then shows), as rinkside_texts does.
"""

# <0> is the game's own placeholder (gEaso.formatString).
TEXTS = {
    # Game browser: the status column of a match in progress, the A legend.
    "RS_GB_LIVE": "In Progress",
    "RS_GB_LIVE_WATCHING": "In Progress - <0> Watching",
    "RS_SPECTATE": "Spectate",
    # The tag under the scorebug while spectating, and its controls line.
    "RS_SPECTATING": "SPECTATING",
    "RS_SPEC_LIVE": "LIVE",
    "RS_SPEC_CATCHUP": "Catching up...",
    "RS_SPEC_LEGEND": "LB/RB  Camera     Y  Next Player     START  Menu",
    # Spectator pause menu.
    "RS_CAMERA": "Camera",
    "RS_CAM_BROADCAST": "Broadcast",
    "RS_CAM_PUCK": "Follow Puck",
    "RS_CAM_PLAYER": "Follow Player",
    "RS_NEXT_PLAYER": "Next Player",
    "RS_PREV_PLAYER": "Previous Player",
    "RS_STOP_SPECTATING": "Stop Spectating",
    "RS_STOP_SPECTATING_CONFIRM": "Stop spectating this match and return to the menus?",
    # Players' pause menu.
    "RS_N_WATCHING": "<0> Watching",
    # Its Forfeit item (team games, online/client/match/forfeit.h) and the confirm.
    "RS_FORFEIT": "Forfeit",
    "RS_FORFEIT_CONFIRM": "Are you sure you want to start a vote to forfeit?",
    # The website's Watch button.
    "RS_JOINING_SPECTATE": "Joining match to spectate...",
    "RS_SPECTATE_FAILED": "The match could not be joined. It may have ended, or it does not allow spectators.",
    # Blaze refused a new game: a draining slot or an outdated game (online/client/network/version_refusal.cpp,
    # whose English fallback must match).
    "RS_VERSION_OUT_OF_SYNC": "Client version and server version out of sync, please update your game.",
}


def spectate_texts(text):
    """Adds the missing TEXTS to `text` (a loc.LocFile). The number of texts added."""
    codes = text._codes(text.tree)
    added = 0
    for key, value in TEXTS.items():
        if text.get(key) or not all(c in codes for c in (key + value).encode("utf-8")):
            continue
        text.set(key, value)
        added += 1
    return added
