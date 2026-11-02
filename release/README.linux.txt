RinkSide for Linux (NHL Legacy online)
======================================

You need your own NHL Legacy disc image (a raw .iso of the Xbox 360 disc).
No game files ship in this download.

1. Start RinkSide:   ./rinkside
   (or run rinkside-setup, which installs RinkSide where you choose and adds
   it to your applications menu). rinkside is an AppImage: if it says FUSE
   is missing, install libfuse2 or start it with
   ./rinkside --appimage-extract-and-run
2. Install: pick your .iso and an install folder (about 10 GB).
3. Play: sign in, then Play online.

The game is a Windows program. RinkSide runs it through Steam's Proton (the
newest one installed) or, without Steam, wine. Settings > Linux shows what it
found and lets you pick another Proton or wine.

Requirements
- glibc 2.35 or newer (Ubuntu 22.04, Fedora 36 and newer, current SteamOS and Bazzite)
- A Vulkan driver for your GPU (Mesa or NVIDIA)
- Steam with any Proton from its library (Proton 11 is tested), or wine
- The same Proton/wine also unpacks the game's archives during the install

Files
- Settings and saves: ~/.config/NHLLegacyOnline
- The game's Wine prefix: ~/.local/share/RinkSide/prefix

RinkSide updates itself when it starts (Settings > Updates).
