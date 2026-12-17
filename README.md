# DOOM for Virtual Boy

A port of viciious/d32xr (the Doom 32X Resurrection engine) to the Nintendo
Virtual Boy, built with sttng/v810-gcc.

The porting was done with heavy support from Claude.ai

## Building

1. Build sttng/v810-gcc (its scripts need autoconf: on Ubuntu,
   `sudo apt install autoconf`) and put its `bin` in `PATH` (or pass
   `V810=/path/to/bin/v810-` to make).
2. Build salvador (github.com/emmanuel-marty/salvador, v1.4.2, commit
   1662b62), the ZX0 packer, and put `salvador` in `PATH`, or pass
   `--salvador path`.
3. Optional: build ZokumBSP (github.com/zokum-no/zokumbsp, commit 22af6de;
   later commits don't build on Linux) and put `zokumbsp` in `PATH`, or
   pass `--zokumbsp path`. It rebuilds the maps' nodes: 0.2% faster, but
   the WAD is 7.6 KB bigger than with Resurrection's own (`--zokumbsp ""`).
4. Build the WAD from **your own** Doom 32X Resurrection ROM (d32xr's
   release, v3.5):

       python3 tools/mk32xvbwad.py "Doom 32X Resurrection v3.5.32x" build/vbdoom.wad

   | Part | Source |
   |---|---|
   | Maps, textures, flats, skies | the Resurrection ROM: the 17 maps of the 32X version, Tower of Babel, Episode 3 and Dis |
   | Sprites, palette, grey levels | `data/sprites`, `data/palette.png`, `data/greys.json` |
   | Status bar, faces, menu font and graphics | `data/graphics` |
   | Sound effects | `data/sounds` |
   | Music | `data/music` (`--music`) |

   The files in `data/` are converted already; `data/README.md` describes
   them and their order in `data/content.json`. The sprites and palette are
   based on the Doom 32X ROM's; the player's and the item respawn fog's
   frames, which the 32X lacks (it has no multiplayer), on Resurrection's
   front views. The 32X shows a monster from the front wherever it looks;
   the side and back views of the monsters and the player are
   Resurrection's, one side the other's mirror image: eight views for the
   Zombieman, Shotgun Guy, Imp, Demon and Spectre, Cacodemon and Lost
   Soul; four (front, sides, back) for the player, the Baron of Hell and
   the Cyberdemon, which leave out the diagonal ones for ROM space and show
   the nearest view instead. As in Resurrection, monsters that have views fight each
   other. The sound effects are based on Resurrection's (the PC
   version's) and lack NOWAY and SKLDTH, for which the game plays OOF, as on
   the 32X. Upper and lower wall textures missing in the maps ("-" where
   the wall shows, or a texture Resurrection lacks) are taken from a
   neighbour. Door specials on one-sided lines (four door frames in Unholy
   Cathedral, as on the PC) are dropped: using one stopped the game with
   an error.

   The levels, numbered as in Resurrection: MAP01-24 in play order, the
   32X's MAP01-15, then Tower of Babel (MAP16), Episode 3 (MAP17-23, Hell
   Keep to Limbo) and Dis (MAP24), where the game ends; then the secret
   levels Military Base (MAP25, from Toxin Refinery), Fortress of Mystery
   (MAP26, from Command Center) and Hell Gate (MAP27, from Mt Erebus). The
   32X has no Cyberdemon and Spider Mastermind. The Cyberdemon is
   Resurrection's at 0.85 of its size, in four views. The Spider Mastermind is similar to the SNES Doom
   cartridge's: front views, about 0.85 of the PC's size, 10 frames; a
   frame it lacks shows one it has. Levels whose tune is missing play
   another (`vb/vbsound.c`).

5. `make` builds `build/vbdoom.vb` (2 MB; `make ROMSIZE=0x400000` for 4 MB).

Rebuild the WAD after updating the source: the WAD format changes with it.

### Test builds

- `make EXTRA="-DVB_AUTOSTART -DVB_STARTMAP=n"`: start straight into MAPnn.
- `make EXTRA="-DVB_AUTOSTART -DVB_BENCH"`: benchmark. One tic per frame, a
  fixed seed and a fixed walk through MAP01, so every build draws the same
  160 frames. Their time ends up in `vb_bench[0]` and on screen. Add
  `-DBENCH_LOW=1` for Low detail, `-DBENCH_AT=x,y,angle` to start elsewhere,
  `-DVB_BENCH_PARTS` for a breakdown by rendering phase.
- `make EXTRA="-DVB_TIMINGTEST"`: a ROM that measures load, store, branch
  and cache timings and prints them.
- `make host`: `build/hostdoom`, a 32-bit PC harness that runs the engine
  and VB layer on simulated VIP memory and writes frames (with the status
  bar layer) as PGM: `hostdoom vbdoom.wad [frames] [dumpevery] [script]`,
  the script being `frames:keys,...` with keys from `udlrUDLRabst`.
  Environment switches: `MAP=n`, `LOWRES`, `FLATS=0..2`, `MONO`, `NOCLAMP`,
  `ALWAYSRUN`, `DUMPR` (right eye too), `MELTDUMP` (every melt step to
  `out/m####.pgm`), `MELTNOCOPY` (melt in place). After a melt it reports
  whether the result equals the new frame.

## Controls

| Virtual Boy | Doom |
|---|---|
| Left D-pad | move, turn; menus |
| Right D-pad left | run (alone: faster turning) |
| Right D-pad up/down | next/previous weapon |
| A | fire; menu select |
| B | use; menu back |
| L / R | strafe left / right |
| Start | menu |
| Select | automap |

With Options > Controls > Always run on, the run button walks instead.
Options > Help shows the controls in the game.

Options > Controls > Rumble (off by default) drives a Rumble Pack (the Hyper
Rumble Pack) on the link port: when the player is hurt it plays a Strong
Click at 30%, 60% or 100% for up to 10, up to 25 or more damage in a tic.
Starting or joining a multiplayer game turns it off, as the pack and the
other Virtual Boy share the port.

Cheats, as in Doom 32X Resurrection (single player, with the menu open):
hold Left D-pad up + A + B + Right D-pad left for all keys, weapons, ammo
and armour (with the automap open: show all things); hold Left D-pad up +
L + R + Right D-pad right to turn god mode on or off (with the automap
open: show all lines).

At power-on, as in Nintendo's games, the precaution warning and the
alignment screen come first; each takes Start only: the warning from 2.7 s
on, the alignment screen from 1.4 s on and with a new press. On the
alignment screen, set the eyepieces' spacing until the corner marks show
in all four corners, and the focus until the logo is sharp.

## Two players

Link two Virtual Boys (or use Lemur's Multiplayer mode). Player 1 picks
New Game > Multiplayer, sets co-op or deathmatch and starts; player 2 picks
Join Game. Start cancels the wait.

## Layout

- `engine/` d32xr, reduced to what the Virtual Boy build uses.
- `vb/` the Virtual Boy layer: video (`vbdraw.c`), flips, timer and crash
  screens (`vbhal.c`), sound and music (`vbsound.c`), the link port: link
  play and Rumble Pack (`vbnet.c`), saves (`vbsave.c`), system glue
  (`vbsys.c`), startup (`crt0.s`), code placement (`vb.ld`).
- `tools/` the WAD builder (`mk32xvbwad.py`, with `jagwad.py`, `vbwad.py`,
  `pngfile.py`), the converters that made `data/` (`mksprites.py` from
  both ROMs, `mkres.py` with `imaadpcm.py` from Resurrection's) and the
  music converter (`it2vb.py`).
- `data/` the sprites (`sprites`), interface pictures (`graphics`), sound effects (`sounds`), their order (`content.json`),
  palette, grey levels and music (`music`); see `data/README.md`.
- `host/` the PC test harness.

## How it works

- **Memory**: WRAM (64 KB) holds globals, the stack, the renderer's work
  area, the 3D view and its disparity map. VIP memory the display doesn't
  use holds the zone (91 KB) and renderer scratch (19 KB); it is half as
  fast as WRAM. Textures and part of the level data (vertexes, segs, nodes)
  are read in place from ROM, in compact forms the WAD builder makes
  (texture and flat numbers, shared sidedefs, byte-sized fields). What a
  level copies into the zone when it starts (things, linedefs, sidedefs,
  subsectors, sectors, blockmap, reject) is stored ZX0-packed and unpacked
  by `decode()` (`w_wad.c`), as are the texture definitions and the map
  list (read once, at start-up) and pictures that are not drawn while
  playing: the status bar (unpacked once, into VIP characters), its keys,
  the start-up screen and the logo (into the zone while shown) and
  Nightmare's picture and the menu cursor (into the zone while drawn).
- **Images**: textures, flats and sprites hold 16 grey levels, two images
  per byte (one per nibble). The shade tables give each grey level's 2x2
  dither block per light level, with a half for each nibble.
- **Display**: the view is rendered at up to 192x96 (Options > Video >
  Resolution), each pixel a 2x2 block (4x2 in Low detail), into an 18 KB
  WRAM image in framebuffer format. Drawing thus needs no back buffer and
  never reads display memory; the image is copied to the screen at the end.
  A flip enables the VIP's drawing for one frame, which swaps the buffer
  pairs and clears the new back buffer.
- **Stereo 3D**: the view is drawn once, with each pixel's disparity; the
  right eye is made from it by shifting pixels by depth, in the pass that
  copies the left eye. With Depth clamp on (the default) nothing comes in
  front of the screen plane. The weapon has no depth: it is drawn after
  that pass, the same in both eyes.
- **Speed**: the V810 runs code that stays in its 1 KB instruction cache
  several times faster, so the renderer works in phases whose code fits:
  wall prep one step for all walls at a time; walls in two passes (column
  values, then one drawer call per texture, `I_DrawWallRun`); floors and
  ceilings recorded, mapped, then drawn, two rows of a framebuffer byte at
  once. `vb/vb.ld` puts the loops that run together, and the sound
  interrupt, at cache positions (address mod 1024) where they don't evict
  each other; the rest of the code starts at fixed positions in three
  groups, and screens where speed doesn't matter (title, menus,
  intermission, melt) come last, so a change in one place doesn't move the
  game's code. Menus, intermission, finale and map info are compiled
  with `-Os` (smaller), the rest with `-O2`. The positions were picked with
  `VB_BENCH` in VUEPort; `make L_DS=64` and so on try others. 64-bit
  products and quotients use
  the V810's `mul` (all 64 bits) and 32-bit divides, and shade table
  entries are 16-bit, as word loads take twice as long on the 16-bit bus.
- **Status bar**: a VIP world; numbers, face and keys are drawn into its
  characters only when they change. A bare copy of the bar is what erasing
  restores.
- **Sound**: 4-bit samples at 4.2 kHz, two per byte, written from the timer
  interrupt into the volume registers of channels playing a constant wave.
  The sounds playing share the free channels. The interrupt is assembly;
  it comes at the sample rate while a sound plays, 6 times slower
  otherwise.
- **Music**: `it2vb.py` plays the `.it` tunes on the PC, reduced to three
  wave voices and noise drums, and stores per-tick register writes that the
  same interrupt replays. A song is one ZX0-packed stream, unpacked a byte
  at a time as it plays, through a 1 KB ring. While
  music plays, effects use channels 4-5.
- **Link play**: the 32X protocol over the link port. Each tic both machines
  exchange buttons, a consistency check and player 1's tic length; a lost
  link or desync restarts the level.
- **Screen melt**: between screens (not in link play), as in Doom. The VIP
  clears one of its two framebuffer pairs at every flip, so the melt works
  in the displayed pair (the old screen), taking the new screen from the
  back pair, with the VIP's drawing off. Reading VIP memory is slow, so the
  old screen is first copied to WRAM where the idle view buffers have room;
  a step takes up to 17 ms of the 20 ms display frame.
- **Title screen**: the menu's DOOM logo at twice its size, and in front
  of it in 3D the 32X version's fire (PSX Doom's, `engine/m_fire.c`), in
  2x2-pixel cells, until it goes out after 7.8 s (DMAPINFO's
  `stopFireTime`).
- **Diagnostics**: a CPU exception, or 15 s without a new frame, shows the
  PC and a call trace on screen.

## Status

Runs on hardware, in VUEPort, Lemur (also with two linked systems),
Mednafen and the MiSTer core. In VUEPort, with 3D on, the MAP01 benchmark
averages 16.2 fps in full detail and 20.3 fps in Low detail; 12.9 fps from
a busier place (`-DBENCH_AT=-224,-3232,0`) and 8.3 fps among the monsters
of Military Base (`-DVB_STARTMAP=25 -DBENCH_AT=-576,64,0`). Options > Video > Show
fps puts the average fps at the top of the screen, then the frame's time,
game logic (L), 3D view (R) and wait for the display (W) in ms.
