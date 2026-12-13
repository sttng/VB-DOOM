# data

| Folder / file | Contents |
|---|---|
| `graphics/` | Interface pictures and the title (`m_title.png`, `m_title_r.png`), PNG |
| `sounds/` | Sound effects, WAVE |
| `content.json` | The lumps `tools/mk32xvbwad.py` takes from `graphics/` and `sounds/`, in WAD order |
| `music/` | Music, see `music/README.md` |

The interface pictures and sounds are Doom 32X Resurrection's (d32xr's
release, v3.5), already converted to the Virtual Boy's formats.
`tools/mkres.py resurrection.32x` makes them again from that ROM.

## Formats

- **Pictures**: PNG in the four shades black, 1/3, 2/3 and full (any
  colour; the brightest channel counts, other values go to the nearest).
  Transparent pixels (alpha below half) are not drawn. Converted files
  come already dithered, with a red palette.
- **Title**: the same shades, 384 x 224, one picture per eye (3D): the
  entry's `right` names the right eye's; without it both eyes get the
  same. A larger picture is cropped equally on both sides, a smaller one
  gets a black border.
- **Sounds**: WAVE, 8-bit mono at 5555 Hz, holding each 4-bit level as
  level x 16 (128 = silence); stored as it is. A WAVE in any other format
  (8 or 16-bit, any rate, stereo) is converted.

## content.json

One entry per lump, in WAD order:

```json
{"filename": "graphics/micro_10.png", "name": "MICRO_10", "source": "MICRO_I"}
{"name": "DS_START", "virtual": true}
```

- `filename`: the file, relative to `content.json`
- `name`: the lump name in the game's WAD
- `right`: the right eye's picture (the title only)
- `source`: the lump in the Resurrection ROM, where its name differs (used only by `mkres.py`)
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
| `CHAR_065` | 0-25: A-Z, 26-51: a-z, 52: `.`, 53: `!`, 54: `-` |
| `SKILL0` | 0-4: the skill names |
| `FACE00` | 0-41: the faces, 42-47: `STSPLAT0`-`5` (death) |

The font's last three lumps are named `CHAR_123`-`CHAR_125` but hold `.`,
`!` and `-`, not `{ | }`. The ammo panel uses the micro letters B, S, C, R
(14, 12, 16, 15) and the slash (13).

All other lumps (`STBAR`, `I_*`, `M_DOOM`, `M_SKULL1/2`, `O_*`, `M_TITLE`)
can go anywhere. Sounds go anywhere between `DS_START` and `DS_END`.
