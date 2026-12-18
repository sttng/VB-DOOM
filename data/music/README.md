# Music modules

Impulse Tracker (`.it`) versions of the Doom tunes, unchanged from the
`music` folder of Kippykip/GBADoom (https://github.com/Kippykip/GBADoom,
commit 61e40ed9). Per that project's README, the Doom 1 tunes were made
with MS GS wavetable instruments by Sakitoshi. The compositions are Bobby
Prince's.

Only the 23 tunes the game plays are here: those of the 32X's levels (E2M5
plays E1M7's, as in Doom), of Tower of Babel, Slough of Despair,
Pandemonium and Dis (E2M8, E3M2, E3M3, E3M8), and the title, intermission
and finale tunes. The rest of Episode 3 plays the tunes Resurrection gives
it (`vb/vbsound.c`). `tools/mk32xvbwad.py` converts them to VSU music
through `tools/it2vb.py`.
