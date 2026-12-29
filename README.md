# DOOM for Virtual Boy

[viciious/d32xr](https://github.com/viciious/d32xr/) (Doom 32X Resurrection engine) ported to the Nintendo
Virtual Boy, built with sttng/v810-gcc. Ported with heavy support from
Claude.ai.

![Screenshot](https://raw.githubusercontent.com/sttng/VB-DOOM/refs/heads/main/doom-vb.png)

## Building

1. Build sttng/v810-gcc (its scripts need autoconf: on Ubuntu,
   `sudo apt install autoconf`) and put its `bin` in `PATH`, or pass
   `V810=/path/to/bin/v810-` to make.
2. `make salvador` builds the ZX0 packer the WAD builder uses
   (`tools/salvador`).
3. Optional: build ZokumBSP (github.com/zokum-no/zokumbsp, commit 22af6de;
   later ones don't build on Linux) and put it in `PATH`, or pass
   `--zokumbsp path`. It rebuilds the maps' nodes: 0.2% faster, but the WAD
   is 6.7 KB bigger than with Resurrection's nodes (`--zokumbsp ""`).
4. Build the WAD from **your own** Doom 32X Resurrection ROM (v3.5):

       python3 tools/mk32xvbwad.py "Doom 32X Resurrection v3.5.32x" build/vbdoom.wad

5. `make` builds `build/vbdoom.vb` (2 MB; `make ROMSIZE=0x400000` for 4 MB).

Rebuild the WAD after updating the source: its format changes with it.

| Part | Source |
|---|---|
| Maps, textures, flats, skies | the Resurrection ROM |
| Sprites, palette, grey levels | `data/sprites`, `data/palette.png`, `data/greys.json` |
| Status bar, faces, menu font and graphics | `data/graphics` |
| Sound effects | `data/sounds` |
| Music | `data/music` (`--music`) |

`data/` is converted already; `data/README.md` describes it.

### Test builds

- `make EXTRA="-DVB_AUTOSTART -DVB_STARTMAP=n"`: start straight into MAPnn.
- `make EXTRA="-DVB_AUTOSTART -DVB_BENCH"`: benchmark. One tic per frame, a
  fixed seed and a fixed walk through MAP01: every build draws the same 160
  frames. Their time goes to `vb_bench[0]` and on screen. Add
  `-DBENCH_LOW=1` for Low detail, `-DBENCH_AT=x,y,angle` to start elsewhere,
  `-DVB_BENCH_PARTS` for the time of each rendering phase.
- `make EXTRA="-DVB_TIMINGTEST"`: measures load, store, branch and cache
  timings and prints them.
- `make host`: `build/hostdoom`, a 32-bit PC build of the engine and VB
  layer on simulated VIP memory. `hostdoom vbdoom.wad [frames] [dumpevery]
  [script]` writes frames (with the status bar) to `out/f####.pgm` (`out/`
  must exist). The script is `frames:keys,...`, keys from `udlrUDLRabstTm`
  (left and right D-pad, A, B, Start, R, L, Select). Environment switches:
  `MAP=n` (with `make host EXTRA=-DVB_AUTOSTART`), `LOWRES`, `FLATS=0..2`,
  `MONO`, `NOCLAMP`, `ALWAYSRUN`, `DUMPR` (right eye too, `out/r####.pgm`),
  `NOWARP` (no copy of the view to the screen), `MELTDUMP` (each melt step
  to `out/m####.pgm`), `MELTNOCOPY` (melt in place). After a melt it
  reports whether the result equals the new frame.

## Content

- **Levels**, numbered as in Resurrection: MAP01-24 in play order (the 32X's
  MAP01-15, Tower of Babel, Episode 3 from Hell Keep to Limbo, and Dis,
  where the game ends), then the secret levels Military Base (MAP25, from
  Toxin Refinery), Fortress of Mystery (MAP26, from Command Center) and Hell
  Gate (MAP27, from Mt Erebus). Upper and lower textures the maps lack ("-"
  where the wall shows, or one Resurrection lacks) are taken from a
  neighbour. Door specials on one-sided lines (four door frames in Unholy
  Cathedral, as on the PC) are dropped: using one stopped the game.
- **Sprites**: Resurrection's, except the weapons and their muzzle flashes,
  which are the 32X's; the Cyberdemon and the Spider Mastermind at 0.85 of
  their size. Eight views for the Zombieman, Shotgun Guy, Imp, Demon and
  Spectre, Cacodemon, Lost Soul and Baron of Hell; four (front, sides,
  back) for the player, the Cyberdemon and the Spider Mastermind, which
  show the nearest. As in Resurrection, monsters with views fight each
  other.
- **Sounds**: Resurrection's (the PC version's), without NOWAY and SKLDTH:
  the game plays OOF, as on the 32X.
- **Music**: Impulse Tracker versions of the tunes (`data/music`); a level
  whose tune is missing plays another (`vb/vbsound.c`).

## Controls

| Virtual Boy | Doom |
|---|---|
| Left D-pad | move, turn; menus |
| Right D-pad left | run (alone: faster turning) |
| Right D-pad up | next weapon |
| Right D-pad down | previous weapon |
| A | fire; menu select |
| B | use; menu back |
| L / R | strafe left / right |
| Start | menu |
| Select | automap |

With Options > Controls > Always run on, the run button walks. Options >
Help shows the controls in the game.

Options > Controls > Rumble (on by default) drives a Rumble Pack (the Hyper
Rumble Pack) on the link port: damage plays a Buzz at 40%, 60% or 100% (up
to 10, up to 25, more in a tic) at 320 Hz, as the pack's test ROM does.
Starting or joining a multiplayer game turns it off: the pack and the other
Virtual Boy share the port.

Cheats, as in Doom 32X Resurrection (single player, menu open): Left D-pad
up + A + B + Right D-pad left gives all keys, weapons, ammo and armour
(automap open: shows all things); Left D-pad up + L + R + Right D-pad right
turns god mode on or off (automap open: shows all lines).

At power-on, as in Nintendo's games, the precaution warning and the
alignment screen come first. The warning takes Start from 2.7 s on, the
alignment screen a new press from 1.4 s on. On the alignment screen, set
the eyepieces' spacing until the corner marks show in all four corners,
and the focus until the logo is sharp.

## Two players

Link two Virtual Boys (or use Lemur's Multiplayer mode). In the main menu
(after the title, or Options > Game) player 1 picks New Game > Multiplayer,
sets co-op or deathmatch and starts, and player 2 picks Join Game. Start
cancels the wait. Games can't be saved or loaded in link play.

## Demos

After the title, the main menu runs over the demos in `data/demos`, in turn
and over and over, as on the 32X; picking an item leaves them.

To record one, hold L + R while starting a game from New Game's level
screen. That level, single player, goes into the cartridge RAM after the
save slots (up to about 1,200 changes of the buttons) until its end or
Start. Put the save file (`.sav`) in `data/demos` and rebuild the WAD: the
files become DEMO1, DEMO2 ... in name order.

## Layout

- `engine/`: d32xr, reduced to what the Virtual Boy build uses.
- `vb/`: the Virtual Boy layer: video (`vbdraw.c`), flips, timers and error
  screens (`vbhal.c`), the display's column table (`vbcoltab.c`), sound and
  music (`vbsound.c`), link play and Rumble Pack (`vbnet.c`), saves
  (`vbsave.c`), system glue (`vbsys.c`), start-up (`crt0.s`), the WAD in
  the ROM (`wad.s`), code placement (`vb.ld`), the hardware registers
  (`vbhw.h`) and the port's interface (`vbport.h`).
- `tools/`: the WAD builder (`mk32xvbwad.py`, with `jagwad.py`, `vbwad.py`,
  `pngfile.py`, and the ZX0 packer salvador in `salvador/`), the converters
  that made `data/` (`mksprites.py`; `mkres.py` with `imaadpcm.py`) and the
  music converter (`it2vb.py`).
- `data/`: sprites, interface pictures, sound effects, their order
  (`content.json`), palette, grey levels, music and the demos.
- `host/`: the PC test build.

## How it works

- **Memory**: WRAM (64 KB) holds globals, the stack, the renderer's work
  area, the 3D view and its disparities. VIP memory the display doesn't use
  holds the zone (91 KB) and renderer scratch (19 KB); its loads take twice
  as long. Textures, flats, sprites, vertexes and nodes are read in place
  from ROM. What a level reads when it starts (things, linedefs, sidedefs,
  segs, subsectors, sectors, blockmap, reject), in compact forms the WAD
  builder makes, is stored ZX0-packed, as are the texture definitions, the
  map list and the pictures copied before use (status bar, its signs and
  keys, start-up screens, logo, Nightmare!, menu cursor); `decode()` in
  `w_wad.c` unpacks them. The WAD's directory and the sprites' place table
  are little-endian, the V810's order, so a lump is found without swapping.
- **Images**: textures, flats and sprites hold 16 grey levels, two images
  per byte. The shade tables give each grey level's 2x2 dither block per
  light level. Skies are stored as they are drawn (their step and light
  never change): per sky column, the rendered rows of the tallest view in
  framebuffer format, which the drawer copies. A sprite's posts are 2 bytes
  each, each column's posts and pixels following the previous column's; a
  checkpoint every 8 columns gives where they are.
- **Display**: the view is rendered at up to 192x96 (Options > Video >
  Resolution), a pixel per 2x2 block (4x2 in Low detail), into an 18 KB
  WRAM image in framebuffer format: drawing never reads display memory and
  can start before the flip is done. A flip enables the VIP's drawing for
  one frame, which swaps the framebuffer pairs and clears the new back pair.
- **Stereo 3D**: the view is drawn once, with each pixel's disparity; the
  right eye is made from it by shifting pixels by depth while the left eye
  is copied. With Depth clamp on (the default) nothing comes in front of the
  screen plane. The weapon has no depth: it is drawn after that, the same
  in both eyes.
- **Speed**: the V810 runs code that stays in its 1 KB instruction cache
  several times faster, so the renderer works in phases whose code fits:
  wall prep a step at a time for all walls; column values worked out for
  several walls, then their textures drawn, a call each (`I_DrawWallRun`); a
  sprite's or the weapon's columns gathered, then drawn in one call
  (`I_DrawColumnList`), a wall's sky columns likewise copied
  (`I_DrawSkyList`); low-res floors and ceilings recorded, mapped, then
  drawn, two rows of a framebuffer byte at once. With Flats: simple a plane
  is one colour, filled straight from its openings (`I_DrawPotatoPlane`).
  The BSP walk keeps its own stack rather than calling itself, and ends once
  walls cover the whole view; a wall's rows are stepped from column to column
  rather than multiplied. The column loop's 4-row groups, the row pairs'
  loop and the stereo warp's inner loop are in assembly, the first two
  with their loads back to back and their stores spaced out, which the
  V810 runs quicker. `vb/vb.ld` puts loops that run together, and the sound
  interrupt, at cache positions (address mod 1024) where they don't evict
  each other; the rest starts at fixed positions in three groups, rarely run
  code last, so a change in one place doesn't move the game's code. The
  positions were picked with `VB_BENCH` in VUEPort; `make L_DS=64` and so on
  try others. Menus, intermission, finale and map info are compiled with
  `-Os`, the rest with `-O2`. 64-bit products and quotients use the V810's
  `mul` (all 64 bits) and 32-bit divides; shade table entries are 16-bit, as
  word loads take twice as long on the 16-bit bus.
- **Status bar**: a VIP world; numbers, face and keys are drawn into its
  characters only when they change, erased from a bare copy of the bar. It
  runs with the game's tics, as on the 32X; all of it is queued again only
  for a new bar or level.
- **Sound**: 4-bit samples at 4.2 kHz, two per byte, written by the timer
  interrupt into the volume registers of channels playing a constant wave;
  the sounds playing share the free channels. The interrupt, in assembly,
  comes at the sample rate while a sound plays, 6 times slower otherwise.
- **Music**: `it2vb.py` plays the `.it` tunes on the PC, reduced to three
  wave voices and noise drums, and stores per-tick register writes that the
  same interrupt replays. A song is ZX0-packed (in two parts where it loops
  to a later position) and unpacked as it plays through a 1 KB ring. While
  music plays, effects use channels 4-5.
- **Link play**: the 32X protocol over the link port. Each tic both
  machines exchange buttons, a consistency check and player 1's tic length;
  a lost link or desync restarts the level.
- **Screen melt**: between screens (not in link play), as in Doom. A flip
  clears a framebuffer pair, so the melt works in the displayed pair (the
  old screen), taking the new one from the back pair, with the VIP's
  drawing off. VIP memory is slow to read, so the old screen is first
  copied to idle WRAM buffers where they have room.
- **Title screen**: the menu's DOOM logo at twice its size, and in front
  of it in 3D the 32X version's fire (PSX Doom's, `engine/m_fire.c`) in
  2x2-pixel cells, until it goes out after 7.8 s (DMAPINFO's
  `stopFireTime`).
- **Diagnostics**: a CPU exception, or 15 s without a new frame (waiting
  for the other console aside), shows the PC and a call trace on screen;
  I_Error shows its message. The sound stops.

## Status

Runs on hardware, in VUEPort, Lemur (also with two linked systems),
Mednafen and the MiSTer core. In VUEPort, with 3D on, the MAP01 benchmark
averages 19.4 fps in full detail and 22.4 fps in Low detail; 16.6 fps from
a busier place (`-DBENCH_AT=-224,-3232,0`) and 9.9 fps among the monsters
of Military Base (`-DVB_STARTMAP=25 -DBENCH_AT=-576,64,0`). With Options >
Video > Flats: simple, 22.6, 26.0, 17.7 and 10.8 fps. Options > Video
> Show fps shows the average fps, then the frame's time, game logic (L), 3D
view (R) and wait for the display (W) in ms.

## License

All original code, as well as code derived from the 3DO source code, is
available under the MIT license. Code taken from Jaguar DOOM is still under
the original license for that release, which is not compatible with free
software licenses (a source file without a license header stating otherwise
is probably covered by the Jaguar DOOM source license). The rights to the
Jaguar DOOM source code are detailed in id Software's license agreement:
see `license.txt`.

`tools/salvador` keeps its own licenses (zlib; `src/matchfinder.c` CC0;
libdivsufsort MIT): see `tools/salvador/README.md`.
