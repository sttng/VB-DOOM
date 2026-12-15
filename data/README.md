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

All is converted to the Virtual Boy's formats already. The sprites and
palette are based on the Doom 32X ROM's, the player's and the item respawn
fog's frames, the monsters' and the player's side and back views and the
Cyberdemon (at 0.85 of its size) on Doom 32X Resurrection's (d32xr's
release, v3.5); `tools/mksprites.py doom32x.32x resurrection.32x` makes
them, and `greys.json`, again. The Spider Mastermind's (`spid*`) are the
SNES Doom cartridge's (USA, 1995), their colours matched to Doom's palette
and reduced to the same grey levels; `mksprites.py` keeps them and their
`content.json` entries. The interface pictures and
sounds are based on Resurrection's; `tools/mkres.py resurrection.32x`
makes them again. The alignment screen's pieces are VUEngine-Plugins'
AdjustmentScreenNintendo (MIT licence, `graphics/LICENSE-VUEngine.txt`):
the logo on its panel, and the corner mark.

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
- `own`: a picture of ours, not from the Resurrection ROM (`mkres.py` leaves it alone): the font's apostrophe, the text font
- `font`: the text font (`graphics/msgfont.png`, the messages, the help screen and the start-up warning): its characters, in the picture's order; `mk32xvbwad.py` keeps their fill, the engine draws the black outline
- `source`: the lump in the Resurrection ROM, where its name differs (used only by `mkres.py`)
- `same`: a sprite frame shown with another frame's picture (no file; its lumps point at that one's)
- `virtual`: a marker lump with no file

## Order

The engine finds most lumps by name, but for six groups it finds the
first lump by name and the rest by counting on from it. Inside these
groups the order must stay as it is:

| Engine looks up | Then takes (offset: lump) |
|---|---|
| `MINUS` | 1-10: `NUM_0`-`NUM_9`, 11: `PERCENT`, 12-14: `CKEY_B/Y/R`, 15-17: `SKEY_B/Y/R` |
| `NUM_0` | 0-9: the digits |
| `MICRO_0` | 0-9: digits, 10-16: `MICRO_10`-`16` = letters I, K, S, slash, B, R, C |
| `CHAR_065` | 0-25: A-Z, 26-51: a-z, 52: `.`, 53: `!`, 54: `-`, 55: `'` |
| `FACE00` | 0-41: the faces, 42-47: `STSPLAT0`-`5` (death) |

The font's lumps `CHAR_123`-`CHAR_125` hold `.`, `!` and `-`, not `{ | }`;
`CHAR_039` (`'`) comes last. The skill names and the intermission's words
are words in this font, but Nightmare! is its own picture, `SKILL4`. The
ammo panel uses the micro letters B, S, C, R (14, 12, 16, 15) and the
slash (13).

Sprites go between `S_START` and `S_END`, in any order (the engine finds
them by name), a `same` entry after the one it names. A sprite's name ends
in its frame and view, as in Doom: `TROOA0` is frame A for every view,
`TROOA5` its back view, `TROOA3A7` its side view (3), mirrored for the
other side (7). The game shows four views (1 front, 3 and 7 sides, 5
back); a view without a lump shows the frame's `0` lump, here the front. All other lumps (`STBAR`, `I_*`, `M_DOOM`, `M_SKULL1/2`,
`O_*`, `VBALIGN`, `VBMARK`) can go anywhere. Sounds go anywhere
between `DS_START` and `DS_END`.
