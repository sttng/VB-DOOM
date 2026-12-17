#!/usr/bin/env python3
"""
mkres.py - convert the interface pictures and sound effects of the Doom 32X
Resurrection ROM (d32xr's release, v3.5) to the Virtual Boy's formats and
store them in data/graphics and data/sounds as files any program opens:

  * pictures: PNG in the VB's four shades (palette: black, 1/3, 2/3 and
    full red, and a transparent entry), dithered, as the game shows them.
    The status bar is cut from 40 to 32 rows
  * sound effects: WAVE, 8-bit mono at the VB driver's rate (4167 Hz),
    resampled with a low-pass filter and the treble raised 4 dB above
    1.2 kHz (vbwad.py's SFX_TREBLE_*), its 4-bit levels stored as
    level x 16 (128 = silence); an entry's "even" (seconds) evens out the
    level of the sound's start (vbwad.py's even_level)

data/content.json lists them in the order the engine takes them (it counts
some from the first of a group): our lump name, the file, and
Resurrection's lump name where it differs. mk32xvbwad.py packs them into
the game's WAD as they are.

usage: mkres.py resurrection.32x [data/content.json]
"""
import sys, os, argparse, json, struct, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from jagwad import JagWad, jag_pic
import vbwad as vw
import imaadpcm
from pngfile import write_png
from mk32xvbwad import extract_iwad, engine_names

CONTENT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'content.json')

# the 32X bar's rows that are kept: its top edge, the labels, numbers and
# boxes (3-31) and its bottom edge; 1-2 and 32-37 are plain stone. Everything
# drawn on it moves up 2 rows (st_main.h)
STBAR32X_ROWS = [0] + list(range(3, 32)) + [38, 39]

def shades(name, pic, pal):
    """Resurrection's picture (jag_pic) in the VB's four shades"""
    w, h, rows = pic
    rgb = [[None if c is None else tuple(pal[c*3:c*3+3]) for c in r] for r in rows]
    if name == 'STBAR':
        assert h == 40, 'the 32X status bar should be 40 rows, not %d' % h
        black = tuple(pal[0:3])
        rgb = [[(c if c is not None else black) for c in rgb[y]] for y in STBAR32X_ROWS]
        # darker than the other pictures: the stone is light, and the digits
        # and the face have to stand out on it in four shades
        return w, len(rgb), vw.vb_shades(rgb, gamma=1.6)
    if name.startswith(('MICRO_', 'CKEY_', 'SKEY_', 'M_DOOM', 'I_', 'O_')):
        # full contrast (the keys are dark blue, red and yellow)
        return w, h, vw.vb_shades(rgb, gamma=0.75, normalize=True)
    return w, h, vw.vb_shades(rgb)

def write_shades(path, w, h, rows):
    """rows[y][x]: shade 0..3, or None (palette entry 4, transparent)"""
    clear = any(c is None for r in rows for c in r)
    write_png(path, w, h, [[4 if c is None else c for c in r] for r in rows],
              [(0, 0, 0), (85, 0, 0), (170, 0, 0), (255, 0, 0)] + ([(0, 0, 0)] if clear else []),
              clear=4 if clear else None)

def write_wav(path, levels):
    with wave.open(path, 'wb') as f:
        f.setnchannels(1); f.setsampwidth(1); f.setframerate(vw.SFX_RATE)
        f.writeframes(bytes(v << 4 for v in levels))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('res', help='Doom 32X Resurrection ROM (or its WAD)')
    ap.add_argument('content', nargs='?', default=CONTENT, help='the list, paths relative to it (default: data/content.json)')
    a = ap.parse_args()
    res = JagWad(extract_iwad(a.res))
    pal = res.data(res.num('PLAYPALS'))[:768]
    sounds_used = engine_names()[0]
    n = [0, 0]
    insprites = False
    for e in json.load(open(a.content)):
        # the alignment screen's pieces, the fonts, the big digits (with
        # % and -) and Nightmare! are ours; the sprites are mksprites.py's
        if e.get('virtual'):
            insprites = {'S_START': True, 'S_END': False}.get(e['name'], insprites)
            continue
        if insprites or e.get('plain') or e.get('own'):
            continue
        k = res.num(e.get('source', e['name']))
        if k < 0:
            raise SystemExit('%s: %s missing' % (a.res, e.get('source', e['name'])))
        path = os.path.join(os.path.dirname(a.content), e['filename'])
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if path.lower().endswith('.wav'):
            if e['name'] not in sounds_used:
                raise SystemExit('%s is not a sound the game has' % e['name'])
            rate, smp = imaadpcm.decode(res.data(k))
            write_wav(path, vw.vb_sfx_levels([v / 256.0 + 128 for v in smp], rate, even=e.get('even')))
            n[1] += 1
        else:
            write_shades(path, *shades(e['name'], jag_pic(res.data(k)), pal))
            n[0] += 1
    print('%d pictures, %d sound effects' % tuple(n))

if __name__ == '__main__':
    main()
