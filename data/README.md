# data

| Folder / file | Contents |
|---|---|
| `sprites/` | Sprites, PNG |
| `graphics/` | Interface pictures (the title screen shows `m_doom.png`) and the alignment screen's pieces (`vbalign.png`, `vbmark.png`), PNG |
| `sounds/` | Sound effects, WAVE |
| `content.json` | The lumps `tools/mk32xvbwad.py` takes from `sprites/`, `graphics/` and `sounds/`, in WAD order |
| `palette.png` | The palette (flashes, automap) |
| `greys.json` | The 16 grey levels of walls, floors and sprites |
| `music/` | Music, see `music/README.md` |

All is converted to the Virtual Boy's formats already. Sources:

- **Sprites, palette** (`tools/mksprites.py doom32x.32x resurrection.32x`
  makes them and `greys.json` again): the Doom 32X ROM's; from Doom 32X
  Resurrection (d32xr's release, v3.5) the player's and the item respawn
  fog's frames, the monsters' and the player's side, diagonal and back
  views, and the Cyberdemon (at 0.85 of its size); frames no state shows
  left out. The Spider Mastermind (`spid*`) is the SNES Doom cartridge's
  (USA, 1995), its colours matched to Doom's palette and reduced to the
  same grey levels; `mksprites.py` keeps it and its `content.json` entries.
- **Sounds and interface pictures** not `own` or `plain` in `content.json`:
  Resurrection's (`tools/mkres.py resurrection.32x` makes them again).
- **Menu font** (`graphics/char_*.png`): DBIGFU from "Improved DBigFont +
  Variants" (Doom's menu font as ZDoom's big font, by randi, edited by
  Jimmy, some large capitals by Eriance; the glyphs id Software's), its
  outline black, its fill dithered in 2/3 and full red. The capitals, `'`,
  `!` and `?` have an empty top row; the small capitals, `.`, `-` and `:`
  don't, and the engine draws them 4 rows lower.
- **Big digits**, `%` and `-` (`graphics/num_*.png`, `percent.png`,
  `minus.png`: the status bar, the menus and the intermission): drawn for
  this port in the font's style, converted the same way, with the same
  empty top row. Nightmare! (`graphics/skill4.png`): the font's letters
  with icicles, converted the same way, with the same empty top row.
- **Alignment screen** (`vbalign.png`, the logo on its panel, and
  `vbmark.png`, the corner mark): VUEngine-Plugins' AdjustmentScreenNintendo
  (MIT licence, `graphics/LICENSE-VUEngine.txt`).

`graphics/stbar.png` is edited by hand (the labels): `mkres.py` would
overwrite it with the converted original.

## Formats

- **Pictures**: PNG in the four shades black, 1/3, 2/3 and full (any
  colour; the brightest channel counts, other values go to the nearest).
  Transparent pixels (alpha below half) are not drawn. Converted files
  come already dithered, with a red palette.
- **Alignment screen**: the same shades, no transparency, at their own
  size. The engine draws them at VUEngine's positions: `vbalign.png`
  (144 x 96) 64 rows down and centred, `vbmark.png` (16 x 16) in two
  corners per eye; heights and positions are multiples of 16 rows.
- **Sprites**: PNG in the 16 grey levels (level x 17; other values go to
  the nearest), transparent where not drawn; the offsets in a `grAb` chunk
  (as SLADE writes it). The light level darkens them in the game.
- **Palette**: PNG, 16 x 16 pixels, one per colour, in index order.
- **Grey levels**: for each of the 16, the range of luminances (each
  colour's, 0..1, to the power `gamma`) it takes, and its dither level at
  each of the 33 light rows. `mk32xvbwad.py` reduces Resurrection's
  textures and flats to these levels and builds the shade tables from
  them; `mksprites.py` chose them for those textures and flats and the
  sprites together.
- **Sounds**: WAVE, 8-bit mono at 4167 Hz, holding each 4-bit level as
  level x 16 (128 = silence); stored as it is. A WAVE in any other format
  (8 or 16-bit, any rate, stereo) is converted the same way as
  Resurrection's: resampled with a low-pass filter, the treble raised 4 dB
  above 1.2 kHz, scaled to the 4 bits (`tools/vbwad.py`, `SFX_*`).

## content.json

One entry per lump, in WAD order:

```json
{"filename": "graphics/micro_10.png", "name": "MICRO_10", "source": "MICRO_I"}
{"name": "DS_START", "virtual": true}
{"filename": "sprites/trooa0.png", "name": "TROOA0"}
```

- `filename`: the file, relative to `content.json`
- `name`: the lump name in the game's WAD
- `plain`: a picture without transparency at its own size (the alignment screen's pieces)
- `own`: a picture of ours, not from the Resurrection ROM (`mkres.py` leaves it alone): the menu font, the big digits, Nightmare!, the text font
- `font`: the text font (`graphics/msgfont.png`, the messages and the help screen): its characters, in the picture's order; `mk32xvbwad.py` keeps their fill, the engine draws the black outline
- `source`: the lump in the Resurrection ROM, where its name differs (used only by `mkres.py`)
- `even`: a sound whose first seconds `mkres.py` evens out in level (the chainsaw's idle, which the game restarts every 0.19-0.31 s)
- `same`: a sprite frame shown with another frame's picture (no file; its lumps point at that one's)
- `virtual`: a marker lump with no file

## Order

The engine finds most lumps by name, but for five groups it finds the
first lump by name and the rest by counting on from it. Inside these
groups the order must stay as it is:

| Engine looks up | Then takes (offset: lump) |
|---|---|
| `MINUS` | 1-10: `NUM_0`-`NUM_9`, 11: `PERCENT`, 12-14: `CKEY_B/Y/R`, 15-17: `SKEY_B/Y/R` |
| `NUM_0` | 0-9: the digits |
| `MICRO_0` | 0-9: digits, 10-16: `MICRO_10`-`16` = letters I, K, S, slash, B, R, C |
| `CHAR_065` | 0-25: A-Z, 26-51: a-z, 52: `.`, 53: `!`, 54: `-`, 55: `?`, 56: `'`, 57: `:` |
| `FACE00` | 0-41: the faces, 42-47: `STSPLAT0`-`5` (death) |

The font's lumps `CHAR_123`-`CHAR_125` hold `.`, `!` and `-`, not `{ | }`;
`CHAR_063` (`?`), `CHAR_039` (`'`) and `CHAR_058` (`:`) come last. The
skill names and the intermission's words are words in this font, but
Nightmare! is its own picture, `SKILL4`. The ammo panel uses the micro
letters B, S, C, R (14, 12, 16, 15) and the slash (13).

Sprites go between `S_START` and `S_END`, in any order (the engine finds
them by name), a `same` entry after the one it names. A sprite's name ends
in its frame and view, as in Doom: `TROOA0` is frame A for every view,
`TROOA5` its back view, `TROOA3A7` its side view (3), mirrored for the
other side (7). A frame shows eight views (1 front, then round to 8) if
it has a diagonal one (2, 4, 6, 8), else four (1 front, 3 and 7 sides, 5
back), and a thing seen from in between shows the nearest; a view without
a lump shows the frame's `0` lump, here the front. The Zombieman, Shotgun
Guy, Imp, Demon and Spectre, Cacodemon, Lost Soul and Baron of Hell have
eight views, the player and the Cyberdemon four. All other lumps
(`STBAR`, `SKILL4`, `M_DOOM`, `M_SKULL1/2`, `O_*`, `MSGFONT`, `VBALIGN`,
`VBMARK`) can go anywhere. Sounds go anywhere between `DS_START` and
`DS_END`.
