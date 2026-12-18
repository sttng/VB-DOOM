#!/usr/bin/env python3
"""
mksprites.py - make data/sprites, data/palette.png and data/greys.json from
the Doom 32X ROM and the Doom 32X Resurrection ROM:

  * data/sprites/*.png: a PNG per sprite lump in the 16 grey levels (level
    x 17), transparent where not drawn, the offsets in a grAb chunk (as
    SLADE keeps them). Frames no state shows are left out
  * data/palette.png: the 32X palette, 16 x 16 pixels (flashes, automap;
    the other PLAYPALS palettes are not read)
  * data/greys.json: the 16 grey levels (luminance ranges) and each one's
    dither level per light row, chosen for Resurrection's textures, flats
    and sprite front views and the 32X's weapons together

The sprites are those the 32X has, from Resurrection, except the weapons
and their muzzle flashes (WEAPONS), which stay the 32X's; one Resurrection
lacks is left out. From Resurrection:
  * the front views, named with rotation 0 (TROOA0, SARGA0C0)
  * the other views of VIEWS (the monsters in DIAGONALS all eight, the
    player sides and back), named as Doom names them (TROOA3A7, TROOA5); of
    a mirrored pair (2/8, 3/7, 4/6) the first is kept. They take the grey
    levels as they are (they don't weigh in)
  * the Cyberdemon and the Spider Mastermind, which the 32X lacks, at 0.85
    of their size (BOSS_SCALE): the frames before the death in four views,
    the death frames from the front; scaled in luminance, each pixel
    averaged over the area it covers, shown where half covered or more

content.json's entries between S_START and S_END are these sprites; the
PNGs of sprites no longer made are removed.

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

WEAPONS = ('PUNG', 'SAWG', 'PISG', 'PISF', 'SHTG', 'SHTF', 'CHGG', 'CHGF',
           'MISG', 'MISF', 'PLSG', 'PLSF', 'BFGG', 'BFGF')

def res_fronts(r, sprite):
    """Resurrection's front views of a sprite: [(name, header, pixels)], its
    lumps of rotation 0 or 1, named by those with rotation 0 (SARGA1C1 as
    SARGA0C0, BAL7A1A5 as BAL7A0); d32xr's sprite format"""
    s0, s1 = r.num('S_START'), r.num('S_END')
    out = []
    for k in range(s0 + 1, s1 - 1):
        nm = r.lumps[k][0]
        if nm[:4] != sprite or r.lumps[k + 1][0] != '.':
            continue
        v = [(nm[i], nm[i + 1]) for i in range(4, len(nm) - 1, 2)]
        front = [f for f, rot in v if rot in '01']
        if front:
            out.append((sprite + ''.join(f + '0' for f in front), r.data(k), r.data(k + 1)))
    return out

VIEWS = ('POSS', 'SPOS', 'TROO', 'SARG', 'HEAD', 'BOSS', 'SKUL', 'PLAY')
DIAGONALS = ('POSS', 'SPOS', 'TROO', 'SARG', 'HEAD', 'BOSS', 'SKUL')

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

BOSSES = ('CYBR', 'SPID')
BOSS_SCALE = 0.85

def res_boss(r, rpal, scale, sprite, f=BOSS_SCALE):
    """Resurrection's Cyberdemon or Spider Mastermind at f of its size:
    [(name, w, h, left, top, rows)], the frames before the death from the
    front (CYBRA1), the side (CYBRA3A7) and the back (CYBRA5), and the death
    frames (CYBRH0-P0)"""
    from PIL import Image
    lum, lv = m.pal_lum(rpal), scale['levels']
    def grey(x):
        return min(range(len(lv)), key=lambda g: 0 if lv[g][0] <= x <= lv[g][1]
                   else min(abs(x - lv[g][0]), abs(x - lv[g][1])))
    s0, s1 = r.num('S_START'), r.num('S_END')
    front = [(r.lumps[k][0], r.data(k), r.data(k + 1)) for k in range(s0 + 1, s1 - 1)
             if r.lumps[k][0][:4] == sprite and r.lumps[k + 1][0] == '.' and r.lumps[k][0][5] in '01']
    lumps = sorted(front + res_views(r, sprite), key=lambda x: (x[0][4], x[0][5]))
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

def scale_weights(r, weapons, pal32, fronts, rpal):
    """texel count per luminance: Resurrection's textures, flats and sprite
    front views, the 32X's weapons"""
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
    for _, hdr, pix in weapons:
        add(shown(m.jag_sprite_greys(hdr, pix, ident)[4]), lum32)
    for _, hdr, pix in fronts:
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
    for fn in os.listdir(os.path.join(datadir, 'sprites')):
        if fn.endswith('.png') and fn[:-4].upper() not in names:
            os.remove(os.path.join(datadir, 'sprites', fn))
    # the S_START..S_END part of content.json: these sprites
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
    # the 32X's sprites: its weapons, and which sprites Resurrection's
    # replace (the 32X's order)
    sprites32 = [x for x in jag_sprites(j) if x[0][:4] in sprnames]
    order = list(dict.fromkeys(x[0][:4] for x in sprites32))
    weapons = [x for x in sprites32 if x[0][:4] in WEAPONS]
    fronts = {spr: res_fronts(r, spr) for spr in order if spr not in WEAPONS}
    missing = [spr for spr, f in fronts.items() if not f]
    scale, moved = m.grey_scale(scale_weights(r, weapons, pal32, [x for f in fronts.values() for x in f], rpal))
    g32, gres = m.grey_map(pal32, scale), m.grey_map(rpal, scale)
    # each sprite's front views, then its other views
    sprites, nviews = [], 0
    for spr in order:
        if spr in WEAPONS:
            sprites += [(nm,) + m.jag_sprite_greys(hdr, pix, g32) for nm, hdr, pix in weapons if nm[:4] == spr]
            continue
        sprites += [(nm,) + m.d32xr_sprite_greys(hdr, pix, gres) for nm, hdr, pix in fronts[spr]]
        if spr in VIEWS:
            rots = '2345678' if spr in DIAGONALS else '357'
            v = [(nm,) + m.d32xr_sprite_greys(hdr, pix, gres) for nm, hdr, pix in res_views(r, spr, rots)]
            sprites += v
            nviews += len(v)
    # the bosses, at the end
    bosses = [x for spr in BOSSES for x in res_boss(r, rpal, scale, spr)]
    sprites += bosses
    # frames no state shows (the pistol's D and E, the BFG's C) are not
    # written; they still weigh in the grey levels
    shown = m.engine_frames()
    sprites = [x for x in sprites if any(f in shown.get(x[0][:4], '') for f in x[0][4::2])]
    write_data(os.path.dirname(os.path.abspath(a.content)), a.content, pal32, scale, sprites)
    print('%d sprites (%d the 32X weapons; from Resurrection %d other views, %d boss sprites; '
          'not in Resurrection: %s); 16 grey levels: %.1f%% of texel x light pairs one dither step off'
          % (len(sprites), sum(x[0][:4] in WEAPONS for x in sprites), nviews, len(bosses),
             ' '.join(missing) or 'none', 100 * moved))

if __name__ == '__main__':
    main()
