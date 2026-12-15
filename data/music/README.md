# Music modules

Impulse Tracker (`.it`) versions of the Doom tunes the Virtual Boy build plays,
taken unchanged from the `music` folder of Kippykip/GBADoom
(https://github.com/Kippykip/GBADoom, commit 61e40ed9). Per that project's
README the Doom 1 tunes were made with MS GS wavetable instruments by Sakitoshi.
The compositions are Bobby Prince's music for Doom.

Only the 22 tunes the game plays are here: those of the 32X's levels,
Slough of Despair, Pandemonium and Dis (E3M2, E3M3, E3M8), the title,
intermission and finale. The other levels play one of them
(`vb/vbsound.c`'s table): E2M5 E1M7's, as Doom does; the rest of Episode 3
the ones Resurrection gives them; Tower of Babel Phobos Anomaly's (E2M8's
is left out for space). `tools/mk32xvbwad.py` turns them into VSU music
through `tools/it2vb.py`.
