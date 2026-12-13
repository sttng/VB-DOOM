#!/usr/bin/env python3
"""
mksprites.py - take the sprites and the palette from the Doom 32X ROM, and
the player's frames from the Doom 32X Resurrection ROM, convert them to the
game's 16 grey levels and store them in data/ as files any program opens:

  * data/sprites/*.png: one PNG per sprite lump, 8-bit palette of the 16
    grey levels (level x 17) and a transparent entry; the offsets in a grAb
    chunk, as Doom tools such as SLADE keep them
  * data/palette.png: the 32X palette, 16 x 16 pixels, one per colour (the
    game uses it for the flashes and the automap; the other 14 palettes of
    the 32X's PLAYPALS are not read, R_ColorShiftPalette makes the flashes)
  * data/greys.json: the 16 grey levels, as luminance ranges, and the
    dither level of each at each light row. Chosen for Resurrection's
    textures and flats and these sprites together; mk32xvbwad.py reduces
    the textures and flats to them and builds the shade tables from them

The 32X has one player frame, an 8 x 8 dot (it has no multiplayer). The
player's frames A-W come from Resurrection, as the 32X's monsters have
them: the front view only. data/content.json lists the sprites between
S_START and S_END.

usage: mksprites.py doom32x.32x resurrection.32x [data/content.json]
"""
import sys, os, argparse, json, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from jagwad import JagWad
import mk32xvbwad as m
from pngfile import write_png

CONTENT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'content.json')
GREYPAL = [(g * 17, g * 17, g * 17) for g in range(16)] + [(0, 0, 0)]

def jag_sprites(w, before=None):
    """[(name, header, pixels)]: the sprite lumps before T_START, each a
    header lump followed by its '.' pixel lump"""
    end = w.num('T_START') if before is None else before
    out, k = [], 0
    while k < end:
        nm = w.lumps[k][0]
        if nm != '.' and k + 1 < end and w.lumps[k + 1][0] == '.':
            out.append((nm, w.data(k), w.data(k + 1)))
            k += 2
        else:
            k += 1
    return out

def player_frames(r):
    """Resurrection's player frames A-W, front view: [(name, header, pixels)]
    named as single-view frames (PLAYB0); d32xr's sprite format"""
    s0, s1 = r.num('S_START'), r.num('S_END')
    k, out = s0 + 1, []
    while k < s1:
        nm = r.lumps[k][0]
        if nm[:4] == 'PLAY' and nm[5] in '01' and r.lumps[k + 1][0] == '.':
            out.append(('PLAY' + nm[4] + '0', r.data(k), r.data(k + 1)))
        k += 1
    return out

def scale_weights(r, sprites32, pal32, players, rpal):
    """texel count per luminance: Resurrection's textures and flats, the
    sprites"""
    weight = collections.defaultdict(int)
    def add(data, lum):
        for i, c in collections.Counter(data).items():
            weight[lum[i]] += c
    rlum, lum32 = m.pal_lum(rpal), m.pal_lum(pal32)
    _, texels = m.res_textures(r)
    for d in texels.values():
        add(d, rlum)
    for _, d in m.res_flats(r):
        add(d, rlum)
    ident = list(range(256))
    shown = lambda rows: bytes(c for r in rows for c in r if c is not None)
    for _, hdr, pix in sprites32:
        add(shown(m.jag_sprite_greys(hdr, pix, ident)[4]), lum32)
    for _, hdr, pix in players:
        add(shown(m.d32xr_sprite_greys(hdr, pix, ident)[4]), rlum)
    return weight

def write_sprite(path, w, h, left, top, rows):
    write_png(path, w, h, [[16 if c is None else c for c in r] for r in rows], GREYPAL,
              clear=16, grab=(left, top))

def write_data(datadir, content_path, pal32, scale, sprites):
    """sprites: [(name, w, h, left, top, rows)]"""
    os.makedirs(os.path.join(datadir, 'sprites'), exist_ok=True)
    write_png(os.path.join(datadir, 'palette.png'), 16, 16,
              [[y * 16 + x for x in range(16)] for y in range(16)],
              [tuple(pal32[i*3:i*3+3]) for i in range(256)])
    with open(os.path.join(datadir, 'greys.json'), 'w') as f:
        json.dump({'gamma': 0.75,
                   'levels': scale['levels'],
                   'dither': scale['dither']}, f, indent=None, separators=(', ', ': '))
        f.write('\n')
    names = []
    for nm, w, h, left, top, rows in sprites:
        write_sprite(os.path.join(datadir, 'sprites', nm.lower() + '.png'), w, h, left, top, rows)
        names.append(nm)
    # the S_START..S_END part of content.json
    ents = json.load(open(content_path))
    if any(e.get('name') == 'S_START' for e in ents):
        a = [e.get('name') for e in ents].index('S_START')
        b = [e.get('name') for e in ents].index('S_END')
        ents = ents[:a] + ents[b + 1:]
    ents += [{'name': 'S_START', 'virtual': True}]
    ents += [{'filename': 'sprites/%s.png' % nm.lower(), 'name': nm} for nm in names]
    ents += [{'name': 'S_END', 'virtual': True}]
    with open(content_path, 'w') as f:
        f.write('[\n' + ',\n'.join('    ' + json.dumps(e) for e in ents) + '\n]\n')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom', help='Doom 32X ROM (or its IWAD)')
    ap.add_argument('res', help='Doom 32X Resurrection ROM (or its WAD)')
    ap.add_argument('content', nargs='?', default=CONTENT, help='content.json, in the data folder (default: data/content.json)')
    a = ap.parse_args()
    j = JagWad(m.extract_iwad(a.rom))
    r = JagWad(m.extract_iwad(a.res))
    pal32 = j.data(j.num('PLAYPALS'))[:768]
    rpal = r.data(r.num('PLAYPALS'))[:768]
    sprnames = m.engine_names()[1]
    all32 = [x for x in jag_sprites(j) if x[0][:4] in sprnames]
    at = [x[0] for x in all32].index('PLAYA0')
    sprites32 = all32[:at] + all32[at + 1:]
    players = player_frames(r)
    scale, moved = m.grey_scale(scale_weights(r, sprites32, pal32, players, rpal))
    g32, gres = m.grey_map(pal32, scale), m.grey_map(rpal, scale)
    sprites = [(nm,) + m.jag_sprite_greys(hdr, pix, g32) for nm, hdr, pix in sprites32]
    # the player's frames where the 32X's dot was
    sprites[at:at] = [(nm,) + m.d32xr_sprite_greys(hdr, pix, gres) for nm, hdr, pix in players]
    write_data(os.path.dirname(os.path.abspath(a.content)), a.content, pal32, scale, sprites)
    print('%d sprites (%d player frames from Resurrection); 16 grey levels: %.1f%% of texel x light pairs one dither step off'
          % (len(sprites), len(players), 100 * moved))

if __name__ == '__main__':
    main()
