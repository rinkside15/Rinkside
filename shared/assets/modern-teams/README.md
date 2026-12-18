# Modern NHL frontend marks

Official NHL SVG sources retrieved on 2026-10-24:

* Seattle: https://assets.nhle.com/logos/nhl/svg/SEA_light.svg
* Vegas: https://assets.nhle.com/logos/nhl/svg/VGK_light.svg
* Utah Mammoth: https://assets.nhle.com/logos/nhl/svg/UTA_light.svg

The SVGs are retained as source. The corresponding transparent 256x256 PNGs
were rasterized with Sharp: `trim()`, `resize(224, 224, {fit: 'contain',
background: '#00000000'})`, then a transparent 16-pixel border on each side.
Only the PNGs are embedded as Windows RCDATA resources by `logos.rc.in`.
Building/running the game does not require Sharp or downloading these images.

Team names and marks remain the property of their respective owners; the
repository's software license does not transfer ownership of these marks.

No game dump, BIG wrapper, XPR2 descriptor, captured guest memory, or generated
game texture is distributed here. At startup the game builds its cache-only
wrappers from the player's own supported `t0.big` and `r0.big` assets.
