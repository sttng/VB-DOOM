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

The 32X has no multiplayer, and lacks what only that shows: the player
and the fog where an item respawns (deathmatch) each have one frame, an
8 x 8 dot. Their frames (player A-W, fog A-E) come from Resurrection, as
the 32X's monsters have them: the front view only.

The 32X shows a monster from the front wherever it looks. Resurrection has
the other views; they are added, named as Doom names them (TROOA3A7: frame
A seen from the side, mirrored for the other side; TROOA5): the views from
all eight directions (rotations 2-8) of the monsters in DIAGONALS, the side
and back views (rotations 3, 7 and 5) of the others and the player (VIEWS;
the diagonal views would not fit the 2 MB ROM). Where Resurrection has both
views of a pair (2 and 8, 3 and 7, 4 and 6) as lumps of their own, the
first is kept, mirrored for the other. A frame's front view stays the 0
lump. The added views are converted with the grey levels as they are (they
do not weigh in).

The Cyberdemon, which the 32X lacks, is Resurrection's at 0.85 of its size
(CYBER_SCALE, as SNES Doom's bosses are): frames A-G in the four views
(rotations 1, 3 mirrored for 7, and 5), the death frames H-P. It is scaled
in luminance, each pixel averaged over the area it covers, then reduced to
the grey levels; a pixel half covered or more is shown.

data/content.json lists the sprites between S_START and S_END; entries
this does not make (SNES Doom's Spider Mastermind) are kept.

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

def res_frames(r, sprite, frames):
    """Resurrection's frames of a sprite, front view: [(name, header,
    pixels)] named as single-view frames (PLAYB0); d32xr's sprite format"""
    s0, s1 = r.num('S_START'), r.num('S_END')
    k, out = s0 + 1, []
    while k < s1:
        nm = r.lumps[k][0]
        if nm[:4] == sprite and nm[4] in frames and nm[5] in '01' and r.lumps[k + 1][0] == '.':
            out.append((sprite + nm[4] + '0', r.data(k), r.data(k + 1)))
        k += 1
    return out

VIEWS = ('POSS', 'SPOS', 'TROO', 'SARG', 'HEAD', 'BOSS', 'SKUL', 'PLAY')
DIAGONALS = ('POSS', 'SPOS', 'TROO', 'SARG', 'HEAD', 'SKUL')

# the mirrored pairs of views: 2 and 8, 3 and 7, 4 and 6
MIRROR = {'2': '8', '8': '2', '3': '7', '7': '3', '4': '6', '6': '4'}

def res_views(r, sprite, rots='357'):
    """Resurrection's views of a sprite other than the front: [(name,
    header, pixels)], the lumps of the rotations in rots (the side and back
    views, or all of 2-8). A frame whose two views of a pair are different
    lumps keeps the first, named as mirrored for the other (SARGE3E7)"""
    s0, s1 = r.num('S_START'), r.num('S_END')
    lumps = [(r.lumps[k][0], k) for k in range(s0 + 1, s1 - 1)
             if r.lumps[k][0][:4] == sprite and r.lumps[k + 1][0] == '.']
    views = lambda nm: [(nm[i], nm[i + 1]) for i in range(4, len(nm) - 1, 2)]
    out = []
    for nm, k in lumps:
        v = views(nm)
        if not any(rot in rots for _, rot in v):
            continue
        assert all(rot in rots for _, rot in v), nm
        if len(v) == 1 and v[0][1] in MIRROR:
            frame, rot = v[0]
            other = MIRROR[rot]
            if rot > other and any((frame, other) in views(n) for n, _ in lumps):
                continue
            assert not any((frame, other) in views(n) for n, _ in lumps if len(views(n)) > 1), nm
            nm = sprite + frame + rot + frame + other
        out.append((nm, r.data(k), r.data(k + 1)))
    return out

CYBER_SCALE = 0.85

def res_cyber(r, rpal, scale, f=CYBER_SCALE):
    """Resurrection's Cyberdemon at f of its size: [(name, w, h, left, top,
    rows)], frames A-G from the front (CYBRA1), the side (CYBRA3A7) and the
    back (CYBRA5), and the death frames (CYBRH0-P0)"""
    from PIL import Image
    lum, lv = m.pal_lum(rpal), scale['levels']
    def grey(x):
        return min(range(len(lv)), key=lambda g: 0 if lv[g][0] <= x <= lv[g][1]
                   else min(abs(x - lv[g][0]), abs(x - lv[g][1])))
    s0, s1 = r.num('S_START'), r.num('S_END')
    front = [(r.lumps[k][0], r.data(k), r.data(k + 1)) for k in range(s0 + 1, s1 - 1)
             if r.lumps[k][0][:4] == 'CYBR' and r.lumps[k + 1][0] == '.' and r.lumps[k][0][5] in '01']
    lumps = sorted(front + res_views(r, 'CYBR'), key=lambda x: (x[0][4], x[0][5]))
    out = []
    ident = list(range(256))
    for nm, hdr, pix in lumps:
        w, h, left, top, rows = m.d32xr_sprite_greys(hdr, pix, ident)
        a = Image.new('F', (w, h)); l = Image.new('F', (w, h))
        a.putdata([0.0 if c is None else 1.0 for r_ in rows for c in r_])
        l.putdata([0.0 if c is None else lum[c] for r_ in rows for c in r_])
        W, H = max(1, round(w * f)), max(1, round(h * f))
        a, l = a.resize((W, H), Image.BOX), l.resize((W, H), Image.BOX)
        A, L = list(a.getdata()), list(l.getdata())
        out.append((nm, W, H, round(left * f), round(top * f),
                    [[grey(L[y * W + x] / A[y * W + x]) if A[y * W + x] >= 0.5 else None
                      for x in range(W)] for y in range(H)]))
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
    # the S_START..S_END part of content.json: these sprites, then the
    # entries made elsewhere (SNES Doom's Spider Mastermind and its "same"
    # frames); entries of a sprite this makes go
    ents, keep = json.load(open(content_path)), []
    made = {nm[:4] for nm in names}
    if any(e.get('name') == 'S_START' for e in ents):
        a = [e.get('name') for e in ents].index('S_START')
        b = [e.get('name') for e in ents].index('S_END')
        keep = [e for e in ents[a + 1:b] if e.get('name')[:4] not in made]
        ents = ents[:a] + ents[b + 1:]
    ents += [{'name': 'S_START', 'virtual': True}]
    ents += [{'filename': 'sprites/%s.png' % nm.lower(), 'name': nm} for nm in names]
    ents += keep + [{'name': 'S_END', 'virtual': True}]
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
    # the dots go; Resurrection's frames take their places
    at = [x[0] for x in all32].index('PLAYA0')
    sprites32 = all32[:at] + all32[at + 1:]
    f = [x[0] for x in sprites32].index('IFOGA0')
    sprites32 = sprites32[:f] + sprites32[f + 1:]
    players = res_frames(r, 'PLAY', 'ABCDEFGHIJKLMNOPQRSTUVW')
    fog = res_frames(r, 'IFOG', 'ABCDE')
    scale, moved = m.grey_scale(scale_weights(r, sprites32, pal32, players + fog, rpal))
    g32, gres = m.grey_map(pal32, scale), m.grey_map(rpal, scale)
    sprites = [(nm,) + m.jag_sprite_greys(hdr, pix, g32) for nm, hdr, pix in sprites32]
    # the player's frames where the 32X's dot was
    sprites[at:at] = [(nm,) + m.d32xr_sprite_greys(hdr, pix, gres) for nm, hdr, pix in players]
    f += len(players) if f >= at else 0
    sprites[f:f] = [(nm,) + m.d32xr_sprite_greys(hdr, pix, gres) for nm, hdr, pix in fog]
    # the other views, each sprite's after its front views
    nviews = 0
    for spr in VIEWS:
        rots = '2345678' if spr in DIAGONALS else '357'
        v = [(nm,) + m.d32xr_sprite_greys(hdr, pix, gres) for nm, hdr, pix in res_views(r, spr, rots)]
        at = max(i for i, x in enumerate(sprites) if x[0][:4] == spr) + 1
        sprites[at:at] = v
        nviews += len(v)
    # the Cyberdemon, at the end
    cyber = res_cyber(r, rpal, scale)
    sprites += cyber
    write_data(os.path.dirname(os.path.abspath(a.content)), a.content, pal32, scale, sprites)
    print('%d sprites (%d frames, %d other views and %d Cyberdemon sprites from Resurrection); 16 grey levels: %.1f%% of texel x light pairs one dither step off'
          % (len(sprites), len(players) + len(fog), nviews, len(cyber), 100 * moved))

if __name__ == '__main__':
    main()
