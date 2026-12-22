# The card backgrounds' art (`tools/content/card_art/`)

Every player card background ("banner") but Piracy Screen is a painted picture, `shared/assets/card-art/<id>.jpg`, that the
game moves: it never draws the subject from shapes in code. This is how the pictures are made. How the game shows them:
`documentation/renderer.md`, "Backgrounds".

## Run

```
python3 tools/content/card_art/card_art.py setup              # Blender as a Python module, models, lights, fonts (Python 3.13, Node, ~2 GB)
python3 tools/content/card_art/card_art.py draft koi_pond     # a quick look: out/card-art/contact.png
python3 tools/content/card_art/card_art.py final koi_pond     # the real render, graded and packed into shared/assets/card-art
python3 tools/content/card_previews/card_previews.py launcher # checks, contact sheet, the launcher's pictures
```

No ids: every card (about half an hour on four cores for the final ones). No game, GPU or paid service is needed.

## The look

Modelled on Call of Duty's calling cards, in style only (none of their artwork):

- One big subject, cropped tight, that reads at 74 pixels high.
- Two colours of light: a key and a rim against it. The ends of the card fall off dark.
- Real depth: something in front, the subject, a scene behind, out of focus.
- Clean surfaces. No outlines, hatching or sketch lines.
- Not all of them are 3D: Comic Pow and Great Wave are print art, Frutiger Metro is vector art, Pixel Quest is pixel art, Chalk
  Talk is a chalk board.

## Files

| File | What |
|---|---|
| `card_art.py` | The command: `setup`, `draft`, `final`, `pack` |
| `scenes_*.py` | One `@scene` function a card; it returns the objects that are the hero |
| `studio.py`, `lib.py` | The set: camera framing (the frame at the subject is 8 wide, 2 high, round 0,0,0), lights, materials, loading a model, `shoot` |
| `models.py` | Our own models (shark, duck, cabins, trees ...), each built by code; `studio.load` looks here first |
| `unpack.mjs` | `setup` uses it to make the public-domain pack's models readable for Blender |
| `pixel.py` | Pixel Quest: a 2D game's screen, 128 x 32 pixels |
| `flat.mjs` | The print and vector cards, and Chalk Talk's drawing (SVG through Playwright) |
| `pack.py` | The grade (bloom, contrast, vignette, a card's own in `GRADE`), pixel art left as drawn (`PIXEL`), the packed file |
| `badges.py`, `badge_pack.py` | The player level badges' emblems, below |
| `contact.py` | The sheet of drafts |

## The packed file

One JPEG a card, a column of 1024 x 256 pictures: the scene without its hero; then, if it has a hero, the hero's colours and its
mask (white where it covers); then, for Thunderstorm, the scene lit by the lightning. `online/client/ui/nhl_card_sheet.h` splits
it, in the game and in the preview tool.

Render the hero apart (return it from the scene) only when it can move by itself: something standing on the ground or held by the
scene is better left in the back picture, or given a very small move.

## Adding a card

1. A `@scene` function named as the id, in the `scenes_*.py` it belongs with; `draft` until it reads small.
2. `final <id>`.
3. The game's side: `documentation/renderer.md`, "Adding one".

## The level badges

`card_art.py badges [tier ...]` renders the player level badges' emblems (`badges.py`: all our own models) and packs them into
`shared/assets/level-badges/<tier>.png` (about ten minutes for all six on four cores). A picture is 512 x 640: the emblem, 3 x 3
units of the badge's radius, then the row of four gems lit, which the game lays over the emblem a gem at a time. The gems' places
(`GEMS`) and the shield's outline are in `badges.py`, `badge_pack.py` and `online/client/ui/nhl_level_badge.cpp`: change them
together, and keep the emblem inside `ExtentOf`. Then `card_previews.py badges` and `card_previews.py goal`.

## Where the models come from

Nothing in the pictures may need a credit. A model is either ours (`models.py`) or from `@netforge/asset-library-files`, whose
low-poly models are Kenney's and Quaternius's, CC0 (public domain); so are the light pictures (`@pmndrs/assets`). `load` knows no
other place. Don't add a CC BY model, or any other whose licence asks for a credit.
