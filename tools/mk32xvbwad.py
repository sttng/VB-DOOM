#!/usr/bin/env python3
"""
mk32xvbwad.py - build the Virtual Boy Doom WAD from the Doom 32X
Resurrection ROM (d32xr's release, v3.5) and data/.

From the ROM, the maps (the 32X version's 17, Tower of Babel, Episode 3 and
Dis, numbered as Resurrection does: MAP01-24 in play order, then the secret
levels MAP25-27), textures, flats and skies:
  * textures and flats reduced to data/greys.json's 16 grey levels, two
    images per byte (TEXPOOL, FLATPOOL), with shade tables for either
    nibble (VBCMAP16, VBCMAP8); composite textures made plain; skies in
    the screen form the engine copies (sky_screen)
  * maps: nodes rebuilt by ZokumBSP if found; blockmap lists that end a
    longer one point into it; sidedefs with texture numbers, shared where
    equal; missing upper and lower textures taken from a neighbour; sectors
    with flat numbers; linedefs with byte-sized fields, no door special on
    one-sided lines; what a level copies into RAM ZX0-packed, as are
    TEXTURE1 and DMAPINFO

From data/ (content.json lists the files in WAD order): sprites (SPRPOOL,
POFFSETS), palette, grey levels, interface pictures, sound effects, and
music (through it2vb.py).

usage: mk32xvbwad.py resurrection.32x out.wad
"""
import sys, struct, argparse, os, collections, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from jagwad import JagWad
import vbwad as vw
from pngfile import read_png, read_grab

# numbered as Resurrection's DMAPINFO does (its "mapnumber"): in play order,
# the secret levels last
MAPNAMES = {1: "Hangar", 2: "Plant", 3: "Toxin Refinery", 4: "Command Control",
    5: "Phobos Lab", 6: "Central Processing", 7: "Computer Station",
    8: "Phobos Anomaly", 9: "Deimos Anomaly", 10: "Containment Area",
    11: "Refinery", 12: "Deimos Lab", 13: "Command Center",
    14: "Halls of the Damned", 15: "Spawning Vats", 16: "Tower of Babel",
    17: "Hell Keep", 18: "Slough of Despair", 19: "Pandemonium",
    20: "House of Pain", 21: "Unholy Cathedral", 22: "Mt Erebus",
    23: "Limbo", 24: "Dis", 25: "Military Base",
    26: "Fortress of Mystery", 27: "Hell Gate"}
# Resurrection's lump for a map where its name differs from MAPnn
RESLUMP = {16: 'RMAP16', 18: 'MAP25', 19: 'MAP18', 20: 'MAP19', 21: 'MAP20',
           22: 'MAP21', 23: 'MAP22', 24: 'RMAP23', 25: 'MAP24', 26: 'MAP23', 27: 'MAP16'}
# (next, secret next) where not (number + 1, none); next None: the game ends
MAPNEXT = {3: (4, 25), 13: (14, 26), 22: (23, 27), 24: (None, None),
           25: (4, None), 26: (14, None), 27: (23, None)}
MAPSPECIAL = {8: 'BaronSpecial',                # the barons' death lowers the floor tagged 666
              16: 'CyberdemonSpecial',          # the boss's death ends the level
              24: 'SpiderMastermindSpecial'}
# text screens, '*' starts a line: after Tower of Babel (Episode 2's) and
# at the end
INTERTEXT = {16: "THE CYBERDEMON LORD*HAS BEEN SLAIN AND YOU*ARE TRIUMPHANT! BUT*"
                 "WHEN YOU CLAMBER TO*THE EDGE OF THE MOON*AND LOOK DOWN YOU SEE*"
                 "THE AWFUL TRUTH.**DEIMOS FLOATS ABOVE*HELL ITSELF!**"
                 "YOU THEN RAPPEL DOWN*TO THE SURFACE OF HELL..."}
ENDTEXT = ("     id software*     salutes you!**  the horrors of hell*  could not kill you.*"
           "  their most cunning*  traps were no match*  for you. you have*"
           "  proven yourself the*  best of all!**  congratulations!")

def extract_iwad(path):
    d = open(path, 'rb').read()
    if d[:4] == b'IWAD':
        return path
    # find the IWAD header whose directory is in range (the 32X ROM has it
    # after the lumps, Doom 32X Resurrection right after the header)
    i = 0
    while True:
        i = d.find(b'IWAD', i)
        if i < 0: raise SystemExit('no IWAD in ' + path)
        n, ofs = struct.unpack('>ii', d[i+4:i+12])
        if 0 < n < 5000 and 12 <= ofs <= len(d) - i - 16 * n:
            # (a compressed lump's size is its unpacked size: only its start is checked)
            ends = [struct.unpack('>ii', d[i+ofs+16*k:i+ofs+16*k+8]) for k in range(n)]
            if all(0 <= p <= len(d) - i and 0 <= s for p, s in ends):
                out = path + '.iwad'
                open(out, 'wb').write(d[i:i + max([ofs + 16 * n] + [min(p + s, len(d) - i) for p, s in ends])])
                return out
        i += 4

# ---------------------------------------------------------------------------
# images: 16 grey levels, two images per byte

GREY_LEVELS = 16

def dither_level(lum, row):
    """the 0..12 brightness (2x2 dither of 4 shades) of a colour of
    luminance lum at light row 0..31, or 32 = invulnerability"""
    l = 1.0 - lum if row == 32 else lum * (32 - row) / 32.0
    return max(0, min(12, int(round(l * 12))))

def pal_lum(pal, gamma=0.75):
    """each palette colour's luminance ** gamma, 0..1"""
    return [((0.299*pal[i*3] + 0.587*pal[i*3+1] + 0.114*pal[i*3+2]) / 255.0) ** gamma
            for i in range(len(pal) // 3)]

def grey_scale(weight):
    """The 16 grey levels the textures, flats and sprites are reduced to. A
    colour's brightness on screen at any light row depends only on its
    luminance, so the grey levels are runs of the used luminances, chosen by
    dynamic programming to move the fewest (texel, light row) pairs to
    another dither level (about 6%, by one step). weight: texel count per
    luminance (pal_lum). Returns ({'levels': [lowest, highest luminance] per
    grey level, 'dither': dither level [row][grey]}, the share moved)."""
    ls = sorted(weight)
    n = len(ls)
    lv = [[dither_level(x, r) for r in range(33)] for x in ls]
    # cost[a][b]: weight of the pairs of ls[a:b] off their row's most common level
    cost = [[0] * (n + 1) for _ in range(n)]
    for a in range(n):
        cnt = [collections.Counter() for _ in range(33)]
        best = [0] * 33
        tot = 0
        for b in range(a, n):
            tot += weight[ls[b]]
            for r in range(33):
                c = cnt[r]
                c[lv[b][r]] += weight[ls[b]]
                best[r] = max(best[r], c[lv[b][r]])
            cost[a][b + 1] = tot * 33 - sum(best)
    k = min(GREY_LEVELS, n)
    dp = [[float('inf')] * (n + 1) for _ in range(k + 1)]
    arg = [[0] * (n + 1) for _ in range(k + 1)]
    dp[0][0] = 0
    for j in range(1, k + 1):
        for b in range(j, n + 1):
            for a in range(j - 1, b):
                c = dp[j - 1][a] + cost[a][b]
                if c < dp[j][b]:
                    dp[j][b], arg[j][b] = c, a
    runs = []
    b = n
    for j in range(k, 0, -1):
        runs.append((arg[j][b], b))
        b = arg[j][b]
    runs.reverse()
    lev = [[0] * GREY_LEVELS for _ in range(33)]
    for g, (a, b) in enumerate(runs):
        for r in range(33):
            c = collections.Counter()
            for q in range(a, b):
                c[lv[q][r]] += weight[ls[q]]
            lev[r][g] = c.most_common(1)[0][0]
    moved = dp[k][n] / (sum(weight.values()) * 33)
    return {'levels': [[ls[a], ls[b - 1]] for a, b in runs], 'dither': lev}, moved

def grey_map(pal, scale):
    """every palette index, used or not, to the grey level whose luminances
    hold its own, or the nearest"""
    lv = scale['levels']
    def grey(x):
        return min(range(len(lv)), key=lambda g: 0 if lv[g][0] <= x <= lv[g][1]
                   else min(abs(x - lv[g][0]), abs(x - lv[g][1])))
    return [grey(x) for x in pal_lum(pal)]

def jag_sprite_greys(hdr, pix, grey_of):
    """a 32X/Jaguar sprite (header lump, pixel lump) as (w, h, left, top,
    rows) with rows[y][x] a grey level or None (transparent)"""
    w, h, left, top = struct.unpack('>hhhh', hdr[:8])
    rows = [[None] * w for _ in range(h)]
    for x in range(w):
        ofs = struct.unpack('>H', hdr[8+2*x:10+2*x])[0]
        while hdr[ofs] != 0xff:
            td, ln = hdr[ofs], hdr[ofs+1]
            dofs = struct.unpack('>H', hdr[ofs+2:ofs+4])[0]
            for q in range(ln):
                if 0 <= td + q < h:
                    rows[td + q][x] = grey_of[pix[dofs + q]]
            ofs += 4
    return w, h, left, top, rows

def d32xr_sprite_greys(hdr, pix, grey_of):
    """a d32xr sprite (Resurrection's: header w, h, left, top, column
    offsets, posts of top delta, length - 1 with bit 7 on a column's last,
    pixel offset; an empty column is 0xff) as jag_sprite_greys gives it"""
    w, h, left, top = struct.unpack('>hhhh', hdr[:8])
    rows = [[None] * w for _ in range(h)]
    for x in range(w):
        ofs = struct.unpack('>H', hdr[8+2*x:10+2*x])[0]
        while hdr[ofs] != 0xff:
            td, ln = hdr[ofs], hdr[ofs+1]
            dofs = struct.unpack('>H', hdr[ofs+2:ofs+4])[0]
            for q in range((ln & 0x7f) + 1):
                if 0 <= td + q < h:
                    rows[td + q][x] = grey_of[pix[dofs + q]]
            ofs += 4
            if ln & 0x80:
                break
    return w, h, left, top, rows

SPR_GROUP = 8    # columns a checkpoint covers (the engine's SPR_GROUPSHIFT)

def sprite_lumps(w, h, left, top, rows):
    """a sprite (rows[y][x]: grey level or None) as the engine's header lump
    and its pixels, one grey level a byte, the columns' posts one after the
    other. Header: width, left and top offset (big-endian), then (16 bits
    little-endian from here on) for each SPR_GROUP columns a checkpoint:
    the header offset of its first column's posts and that column's pixel
    offset; a word with bit 15 set; then each column's posts in turn: top
    delta (low byte), length 1-127 (bits 8-14), bit 15 on the column's
    last. 0x80ff is an empty column. A column's pixels follow the previous
    column's, so the engine finds them from the nearest checkpoint"""
    posts, pix = [], bytearray()
    for x in range(w):
        col = []
        y = 0
        while y < h:
            if rows[y][x] is None:
                y += 1; continue
            y0 = y
            while y < h and rows[y][x] is not None and y - y0 < 127:
                y += 1
            assert y0 < 255
            col.append((y0, y - y0))
            pix += bytes(rows[q][x] for q in range(y0, y))
        posts.append(col)
    groups = (w + SPR_GROUP - 1) // SPR_GROUP
    base = 6 + 4 * groups + 2
    ckpt, ents, p = bytearray(), bytearray(), 0
    for x, col in enumerate(posts):
        if x % SPR_GROUP == 0:
            ckpt += struct.pack('<HH', base + len(ents), p)
        if not col:
            ents += struct.pack('<H', 0x80ff)
        for k, (td, ln) in enumerate(col):
            ents += struct.pack('<H', td | ln << 8 | (0x8000 if k == len(col) - 1 else 0))
            p += ln
    assert base + len(ents) < 0x10000 and len(pix) < 0x8000
    return (vw.be16(w) + vw.be16(left) + vw.be16(top) + bytes(ckpt)
            + struct.pack('<H', 0x8000) + bytes(ents)), bytes(pix)

def vbcmap(lev):
    """Shade tables: 2 planes x 33 light rows x 256 16-bit entries, one per
    texel byte (rotated by 128 so the engine can index with a signed byte:
    the V810 only has sign-extending byte loads). Plane 0 shades the byte's
    low nibble, plane 1 its high nibble. Bits 0-3: the left screen column of
    the 2x2 dither block (top 2 bits, bottom 2 bits), bits 8-11: the right.
    16 bits, not 32 with the columns in separate halves: a halfword load
    takes half the time on the V810's 16-bit bus."""
    rank = (0, 3, 2, 1)   # Ltop, Lbot, Rtop, Rbot
    out = bytearray()
    for plane in (0, 1):
        for row in range(33):
            for k in range(256):
                i = (k + 128) & 255
                v = lev[row][(i >> 4) if plane else (i & 15)]
                px = [min(3, (v + rk) >> 2) for rk in rank]
                out += struct.pack('<H', px[0] | (px[1] << 2) | (px[2] << 8) | (px[3] << 10))
    return bytes(out)

# the rows of a sky R_DrawSegSky shows: those of the tallest view
SKYROWS = 96

def sky_screen(img, dither0):
    """A sky (256 x 128 grey levels, column-major) as R_DrawSegSky shows it,
    for I_DrawSkyList to copy: per sky column, the SKYROWS rendered rows as
    two screen columns of SKYROWS / 2 bytes, the left then the right, a
    nibble per rendered row (the even row low), as vbcmap gives them at light
    row 0 (dither0: its dither level per grey level). The sky's step is fixed
    (FRACUNIT + 7281 per rendered row from row 0), so rendered row y always
    shows texel row (y * 72817) >> 16."""
    rank = (0, 3, 2, 1)   # Ltop, Lbot, Rtop, Rbot, as vbcmap
    nib = []
    for g in range(16):
        px = [min(3, (dither0[g] + rk) >> 2) for rk in rank]
        nib.append((px[0] | (px[1] << 2), px[2] | (px[3] << 2)))
    rows = [((y * 72817) >> 16) & 127 for y in range(SKYROWS)]
    out = bytearray()
    for c in range(256):
        col = img[c * 128:(c + 1) * 128]
        for side in (0, 1):
            for k in range(SKYROWS // 2):
                out.append(nib[col[rows[2 * k]]][side] | (nib[col[rows[2 * k + 1]]][side] << 4))
    return bytes(out)

def place_in_lanes(images):
    """two lanes of a pool, filled largest first into the shorter one:
    {key: (lane, offset)}"""
    lanes = [0, 0]
    place = {}
    for key in sorted(images, key=lambda q: (-len(images[q]), q)):
        ln = 0 if lanes[0] <= lanes[1] else 1
        place[key] = (ln, lanes[ln])
        lanes[ln] += len(images[key])
    return place

def nibble_pool(images, place):
    """lane 0 in the low nibbles, lane 1 in the high nibbles"""
    size = max(off + len(images[q]) for q, (ln, off) in place.items())
    pool = bytearray(size)
    for q, (ln, off) in place.items():
        sh = 4 * ln
        for p, g in enumerate(images[q]):
            pool[off + p] |= g << sh
    return bytes(pool)

# ---------------------------------------------------------------------------
# level data in the VB engine's own forms: the engine points straight at
# vertexes and nodes in ROM, and takes segs, blockmap and reject into the
# zone as they are

BOXTOP, BOXBOTTOM, BOXLEFT, BOXRIGHT = 0, 1, 2, 3

def vb_segs(d):
    """mapseg_t (12 bytes) -> seg_t {linedef<<1|side, v1, v2}"""
    o = bytearray()
    for p in range(0, len(d), 12):
        v1, v2, ang, ld, side, ofs = struct.unpack('<hhhhhh', d[p:p+12])
        packed = ((ld & 0xffff) << 1 | (1 if side else 0)) & 0xffff
        o += struct.pack('<Hhh', packed, v1, v2)
    return bytes(o)

def _enc_side(b, outer, pc, nc):
    length = outer[pc] - outer[nc] + 15
    if length < 16:
        return 0
    unit = length // 16
    nu = 0
    length = b[nc] - outer[nc]
    if length > 0:
        nu = min(15, length // unit)
        b[nc] = outer[nc] + nu * unit
    pu = 0
    length = outer[pc] - b[pc]
    if length > 0:
        pu = min(15, length // unit)
        b[pc] = outer[pc] - pu * unit
    return (pu << 4) | nu

def vb_nodes(d, verts):
    """mapnode_t (28 bytes, PC) -> node_t {x,y,dx,dy,children[2],encbbox[2]}
    with the engine's 1/16th-of-parent bbox encoding"""
    nodes = []
    for p in range(0, len(d), 28):
        f = struct.unpack('<4h8h2H', d[p:p+28])
        nodes.append([list(f[0:4]), [list(f[4:8]), list(f[8:12])], [f[12], f[13]], [0, 0]])
    xs = [v[0] for v in verts]; ys = [v[1] for v in verts]
    world = [0, 0, 0, 0]
    world[BOXLEFT] = min(xs); world[BOXRIGHT] = max(xs)
    world[BOXBOTTOM] = min(ys); world[BOXTOP] = max(ys)
    def rec(nn, outer):
        if nn & 0x8000:
            return
        n = nodes[nn]
        for j in range(2):
            bb = n[1][j]
            e = _enc_side(bb, outer, BOXRIGHT, BOXLEFT) << 8
            e |= _enc_side(bb, outer, BOXTOP, BOXBOTTOM)
            n[3][j] = e
            rec(n[2][j], bb)
    if nodes:
        rec(len(nodes) - 1, world)
    o = bytearray()
    for n in nodes:
        o += struct.pack('<4h2H2H', *n[0], *n[2], *n[3])
    return bytes(o)

def bsp_depth(nodes):
    """the levels of a map's BSP tree (node_t; the last node is the root)"""
    depth, todo = 0, [(len(nodes) // 16 - 1, 1)] if nodes else []
    while todo:
        nn, d = todo.pop()
        depth = max(depth, d)
        todo += [(c, d + 1) for c in struct.unpack_from('<2H', nodes, nn * 16 + 8) if not c & 0x8000]
    return depth

def vb_reject(d, numsectors):
    """reject matrix compressed to its upper triangle, as P_LoadRejectMatrix does"""
    outsize = ((numsectors + 1) * numsectors // 2 + 7) // 8
    out = bytearray(outsize)
    outbit, outbyte = 1, 0
    for i in range(numsectors):
        k = i * numsectors
        bit = 1 << ((k + i) & 7)
        for j in range(i, numsectors):
            bytenum = (k + j) // 8
            if bytenum < len(d) and d[bytenum] & bit:
                out[outbyte] |= outbit
            bit <<= 1
            if bit > 0xff: bit = 1
            outbit <<= 1
            if outbit > 0xff:
                outbyte += 1; outbit = 1
    return bytes(out)

def res_textures(r):
    """Doom 32X Resurrection's textures: (TEXTURE1, {name: texels}, {sky
    name: texels}), texels
    column-major w x h palette indices (its lumps carry mip levels after
    them). Its composite textures (a base texture and decals, which d32xr
    combines while drawing, 8 bits a pixel) are made plain textures here, as
    R_InitTextures and R_CompositeColumn would combine them: the base's
    column repeated down the texture, each decal over its rows, clipped to
    the texture, its colour 0 see-through (the 32X's overwrite area skips
    it); their TEXTURE1 entries lose their patches."""
    tex1 = bytearray(r.data(r.num('TEXTURE1')))
    n = struct.unpack('<i', tex1[:4])[0]
    offs = struct.unpack('<%di' % n, tex1[4:4 + 4*n])
    ts, te = r.num('T_START'), r.num('T_END')
    lumps = {r.lumps[k][0]: k for k in range(ts + 1, te)}
    ent = []
    for o in offs:
        nm = bytes(tex1[o:o+8]).rstrip(b'\0').upper().decode()
        w, h = struct.unpack('<hh', tex1[o+12:o+16])
        pc = struct.unpack('<h', tex1[o+20:o+22])[0]
        patches = [struct.unpack('<hhh', tex1[o+22+10*q:o+28+10*q]) for q in range(pc)]
        ent.append((nm, w, h, patches, o))
    raw = {nm: r.data(lumps[nm])[:w*h] for nm, w, h, _, _ in ent if nm in lumps}
    def lumpof(i):
        # a texture's lump, as R_InitTextures sets texture->lumpnum
        nm, w, h, patches, _ = ent[i]
        if nm in raw:
            return nm
        if patches and 0 <= patches[0][2] < len(ent) and patches[0][2] != i:
            return lumpof(patches[0][2])
        return None
    texels = dict(raw)
    for i, (nm, w, h, patches, o) in enumerate(ent):
        if nm in raw or not patches:
            continue
        base = lumpof(i)
        if base is None:
            continue
        decals = []
        for ox, oy, t in patches:
            if not (0 <= t < len(ent)) or lumpof(t) is None:
                continue
            dn = lumpof(t); dw, dh = ent[t][1], ent[t][2]
            if ox >= w or ox + dw - 1 < 0 or oy >= h or oy + dh - 1 < 0:
                continue
            decals.append((ox, min(ox + dw - 1, w - 1), oy, oy + dh - 1, dn, dw, dh))
        bw, bh = ent[[e[0] for e in ent].index(base)][1:3]
        col = bytearray()
        for x in range(w):
            cover = [d for d in decals if d[0] <= x <= d[1]]
            if not cover:
                c = raw[base][(x % bw) * bh:(x % bw) * bh + bh]
                col += bytes(c[y % bh] for y in range(h))
                continue
            dst = bytearray(h)
            for k, (x0, x1, y0, y1, dn, dw, dh) in enumerate(cover):
                c = raw[dn][(x - x0) * dh:(x - x0) * dh + dh]
                if k == 0:
                    for y in range(h):
                        dst[y] = c[y % dh]
                else:
                    for y in range(max(0, y0), min(h, y1 + 1)):
                        dst[y] = c[y - y0] or dst[y]
            col += dst
        texels[nm] = bytes(col)
        struct.pack_into('<h', tex1, o + 20, 0)
    # the skies are lumps of their own (256 x 128, column-major, after
    # T_END), and stay so (sky_screen)
    skies = {}
    for k in range(te + 1, r.num('F_START')):
        nm = r.lumps[k][0]
        if nm.startswith('SKY') and nm not in texels:
            d = r.data(k)
            h = 128; w = (len(d) - 320) // h
            assert w == 256, nm
            skies[nm] = d[:w*h]
    return bytes(tex1), texels, skies

def res_flats(r):
    """Resurrection's flats: [(name, 64 x 64 palette indices)] (its lumps
    carry mip levels after them)"""
    fs, fe = r.num('F_START'), r.num('F_END')
    return [(r.lumps[k][0], r.data(k)[:4096]) for k in range(fs + 1, fe)]

def texture_names(tex1):
    """TEXTURE1's names in order, upper-cased as R_InitTextures keeps them"""
    n = struct.unpack('<i', tex1[:4])[0]
    offs = struct.unpack('<%di' % n, tex1[4:4 + 4*n])
    return [tex1[o:o+8].upper() for o in offs]

def vb_sides(d, texnames):
    """30-byte sidedefs (three 8-character texture names) -> 12 bytes with 16-bit
    texture numbers, looked up as R_TextureNumForName does: "-" and unknown
    names are texture 0, no texture"""
    num = {nm: i for i, nm in reversed(list(enumerate(texnames)))}
    assert len(texnames) <= 0x10000
    def tex(nm):
        if nm[:1] == b'-':
            return 0
        return num.get(nm.split(b'\0')[0].upper().ljust(8, b'\0'), 0)
    o = bytearray()
    for p in range(0, len(d), 30):
        xoff, yoff = struct.unpack('<hh', d[p:p+4])
        top, bot, mid = d[p+4:p+12], d[p+12:p+20], d[p+20:p+28]
        sec, = struct.unpack('<h', d[p+28:p+30])
        o += struct.pack('<hhhHHH', xoff, yoff, sec, tex(top), tex(bot), tex(mid))
    return bytes(o)

MISSING = collections.Counter()     # for the build's report

def fill_missing(lines, sides, sectors, texnames, switches):
    """Upper and lower textures that are "-" or unknown get a neighbour's:
    the other side's texture for that part, else this side's other
    textures, else the other side's others. The engine draws nothing for
    texture 0, and the maps have a few such parts that show (and parts that
    show once a door or lift moves); the 32X drew its first texture there.
    Upper and lower textures are drawn only where the heights differ, so
    the hidden ones change nothing. Never a switch's texture (switches:
    names): a used switch changes the first of its upper, middle and lower
    textures that is one, which would then be the copy. Counted for the
    report: unknown names, and "-" parts that show when the level starts."""
    known = {t.rstrip(b'\0') for t in texnames[1:]}
    sd = [bytearray(sides[p:p+30]) for p in range(0, len(sides), 30)]
    name = lambda s, part: bytes(s[4 + 8*part:12 + 8*part]).split(b'\0')[0].upper()
    good = lambda t: t[:1] != b'-' and t in known
    source = lambda t: good(t) and t not in switches
    sec = [struct.unpack('<hh8s8s', sectors[p:p+20]) for p in range(0, len(sectors), 26)]
    sky = lambda k: sec[k][3].split(b'\0')[0].upper().startswith(b'F_SKY')
    for p in range(0, len(lines), 14):
        s0, s1 = struct.unpack('<hh', lines[p+10:p+14])
        if s0 < 0 or s1 < 0:
            continue
        for a, b in ((s0, s1), (s1, s0)):
            fa, fb = struct.unpack('<h', sd[a][28:30])[0], struct.unpack('<h', sd[b][28:30])[0]
            for part in (0, 1):         # upper, lower
                t = name(sd[a], part)
                if good(t):
                    continue
                order = [(sd[b], part)] + [(sd[a], q) for q in (0, 1, 2) if q != part] + \
                        [(sd[b], q) for q in (0, 1, 2) if q != part]
                new = next((name(s, q) for s, q in order if source(name(s, q))), None)
                if new is None:
                    continue
                if t[:1] != b'-':
                    MISSING[t.decode()] += 1
                elif (part == 1 and sec[fb][0] > sec[fa][0]) or \
                     (part == 0 and sec[fb][1] < sec[fa][1] and not (sky(fa) and sky(fb))):
                    MISSING['-'] += 1
                sd[a][4 + 8*part:12 + 8*part] = new.ljust(8, b'\0')
    return b''.join(bytes(x) for x in sd)

# the specials P_UseSpecialLine opens as a door on the line's other side
MANUAL_DOORS = {1, 26, 27, 28, 31, 32, 33, 34, 117, 118}
DOORLESS = collections.Counter()    # for the build's report

def vb_lines_sides(lines, sides, texnames, sectors, switches):
    """LINEDEFS (14 bytes) -> 12: v1, v2, sidenum[2], then flags (the engine
    keeps the low byte), special and tag as bytes. Sidedefs that are the same
    after vb_sides are shared, except those of special lines (switches and
    scrollers change theirs while playing); unused ones are dropped. A
    manual door special on a line with one side is dropped: there is no
    door behind it, and the engine stops with an error when it is used
    (Unholy Cathedral's door frames have four, as on the PC)."""
    sd = vb_sides(fill_missing(lines, sides, sectors, texnames, switches), texnames)
    rec = [sd[p:p+12] for p in range(0, len(sd), 12)]
    lo = bytearray()
    new_sides, shared, remap = [], {}, {}
    def side(k, special):
        if k < 0:
            return -1
        if special:
            new_sides.append(rec[k]); return len(new_sides) - 1
        if k not in remap:
            if rec[k] not in shared:
                new_sides.append(rec[k]); shared[rec[k]] = len(new_sides) - 1
            remap[k] = shared[rec[k]]
        return remap[k]
    for p in range(0, len(lines), 14):
        v1, v2, flags, special, tag, s0, s1 = struct.unpack('<hhhhhhh', lines[p:p+14])
        assert 0 <= special < 256 and 0 <= tag < 256
        if s1 < 0 and special in MANUAL_DOORS:
            special = 0
            DOORLESS['lines'] += 1
        lo += struct.pack('<hhhhBBBx', v1, v2, side(s0, special), side(s1, special),
                          flags & 0xff, special, tag)
    return bytes(lo), b''.join(new_sides)

def vb_sectors(d, flatnames):
    """SECTORS (26 bytes, flat names) -> 10: floor and ceiling heights, tag,
    then floor flat, ceiling flat (255 = sky), light level and special as
    bytes, as P_LoadSectors used to work them out"""
    num = {nm: i for i, nm in enumerate(flatnames)}     # the last of a name, as R_FlatNumForName
    def flat(nm):
        return num.get(nm.split(b'\0')[0].upper(), 255)
    o = bytearray()
    for p in range(0, len(d), 26):
        fh, ch = struct.unpack('<hh', d[p:p+4])
        fp, cp = d[p+4:p+12], d[p+12:p+20]
        light, special, tag = struct.unpack('<hhh', d[p+20:p+26])
        o += struct.pack('<hhhBBBB', fh, ch, tag, flat(fp),
                         255 if cp[:6].upper() == b'F_SKY1' else flat(cp),
                         min(255, max(0, light)), special if 0 <= special <= 255 else 0)
    return bytes(o)

MAPLUMPS = ['THINGS', 'LINEDEFS', 'SIDEDEFS', 'VERTEXES', 'SEGS',
            'SSECTORS', 'NODES', 'SECTORS', 'REJECT', 'BLOCKMAP']
# copied into RAM (or read once) when a level starts, so they can be stored
# ZX0-packed; the others are read from ROM while playing
PACKED_MAPLUMPS = {'THINGS', 'LINEDEFS', 'SIDEDEFS', 'SEGS', 'SSECTORS', 'SECTORS', 'REJECT', 'BLOCKMAP'}

# pictures stored ZX0-packed where that is smaller: the status bar (copied
# once into VRAM characters) and its minus sign, percent sign and keys
# (copied into the zone); the start-up screen and the logo (copied into
# the zone while shown); Nightmare's picture and the menu cursor (unpacked
# into the zone while drawn, DrawPicLump). Not the big numbers: the menus
# and the intermission read their widths in place (W_POINTLUMPNUM, which
# unpacks into the back buffer)
PACKED_GRAPHICS = {'STBAR', 'MINUS', 'PERCENT'} \
    | {k + c for k in ('CKEY_', 'SKEY_') for c in 'BYR'} \
    | {'VBALIGN', 'VBMARK', 'M_DOOM'} \
    | {'SKILL4', 'M_SKULL1', 'M_SKULL2'}

def share_tails(bm):
    """a blockmap (little-endian: x, y, columns, rows, an offset per block,
    line lists ending in -1) with a list that is the end of a longer one
    stored as a pointer into it (as GBADoom's GbaWadUtil): every block keeps
    the same lines in the same order"""
    w = struct.unpack('<%dH' % (len(bm) // 2), bm)
    nb = w[2] * w[3]
    lists = []
    for b in range(nb):
        p, l = w[4 + b], []
        while w[p] != 0xFFFF:
            l.append(w[p]); p += 1
        lists.append(tuple(l))
    at, body = {}, []
    for l in sorted(set(lists), key=lambda l: (-len(l), l)):    # longest first
        if l in at:
            continue
        start = 4 + nb + len(body)
        body += list(l) + [0xFFFF]
        for k in range(len(l) + 1):
            at.setdefault(l[k:], start + k)
    out = list(w[:4]) + [at[l] for l in lists] + body
    assert max(out[4:4 + nb]) < 0x10000
    return struct.pack('<%dH' % len(out), *out)

def zokumbsp(exe, maps, opts=('-r-', '-bz=0o=1')):
    """Rebuild nodes, segs, subsectors and blockmap with ZokumBSP: its
    blockmap shares identical lists and drops the zero header (the engine
    walks every entry, so it is not needed). The blockmap keeps the 32X's
    grid (o=1): another grid changes collisions slightly. REJECT is kept."""
    import subprocess, tempfile
    with tempfile.TemporaryDirectory() as tmp:
        src, dst = os.path.join(tmp, 'in.wad'), os.path.join(tmp, 'out.wad')
        body, dirs = bytearray(b'PWAD' + bytes(8)), b''
        for mn, lumps in maps:
            for nm, d in [(mn, b'')] + [(ln, lumps[ln]) for ln in MAPLUMPS]:
                dirs += struct.pack('<ii8s', len(body) if d else 0, len(d), nm.encode())
                body += d
        body[4:12] = struct.pack('<ii', len(dirs) // 16, len(body))
        open(src, 'wb').write(bytes(body) + dirs)
        # stdin from /dev/null: ZokumBSP polls the keyboard and would block on a pipe
        subprocess.run([exe, *opts, src, '-o', dst], check=True, stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        d = open(dst, 'rb').read()
    n, off = struct.unpack('<ii', d[4:12])
    ents = [struct.unpack('<ii8s', d[off+16*i:off+16*i+16]) for i in range(n)]
    ents = [(nm.rstrip(b'\0').decode(), d[p:p+sz]) for p, sz, nm in ents]
    out = []
    for k, (nm, _) in enumerate(ents):
        if nm.startswith('MAP'):
            lumps = dict(ents[k+1:k+11])
            assert list(lumps) == MAPLUMPS, nm
            out.append((nm, lumps))
    assert [m for m, _ in out] == [m for m, _ in maps]
    return out

ENGINE = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'engine')

def engine_names():
    """what the engine looks up by name: sound effects, sprites, switch
    texture pairs and animation ranges (textures and flats)"""
    import re
    src = lambda f: open(os.path.join(ENGINE, f)).read()
    sfx = src('sounds.c').split('S_sfxnames[NUMSFX] =')[1].split('};')[0]
    sounds = {('DS' + n).upper() for n in re.findall(r'"(\w+)"', sfx)}
    spr = src('info.c').split('sprnames[NUMSPRITES] =')[1].split('};')[0]
    sprites = set(re.findall(r'"(\w{4})"', spr))
    switches = re.findall(r'\{\s*"(\w+)",\s*"(\w+)"\s*\}', src('p_switch.c'))
    anims = re.findall(r'\{\s*(true|false),\s*"(\w+)",\s*"(\w+)"\s*\}', src('p_spec.c').split('animdefs[] =')[1])
    return sounds, sprites, switches, [(t == 'true', e, st) for t, e, st in anims]

def engine_frames():
    """the sprite frames the engine's states show: {sprite: frame letters}"""
    import re
    shown = {}
    info = open(os.path.join(ENGINE, 'info.c')).read()
    for spr, frame in re.findall(r'STATE\(SPR_(\w{4}),\s*(\d+),', info):
        shown[spr] = shown.get(spr, '') + chr(ord('A') + (int(frame) & 0x7fff))
    return shown

def used_images(texnames, flatnames, used_tex, used_flat, switches, anims):
    """add the switch partners and whole animation ranges of what the maps
    use, as P_InitSwitchList and P_InitPicAnims pair them"""
    tn = [t.rstrip(b'\0').decode() for t in texnames]
    fn = [f.decode() for f in flatnames]
    ut = {tn[i] for i in used_tex if i < len(tn)}
    uf = {fn[i] for i in used_flat if i < len(fn)}
    for a, b in switches:
        if a in ut or b in ut:
            ut |= {a, b}
    for istex, end, start in anims:
        names, used = (tn, ut) if istex else (fn, uf)
        if start in names and end in names:
            i, k = sorted((names.index(start), names.index(end)))
            if used & set(names[i:k+1]):
                used |= set(names[i:k+1])
    return ut, uf

# sounds the 32X version lacks and replaces by another (vb/vbsound.c,
# substitute()); Resurrection lacks NOWAY (OOF in PC Doom too, the same file)
# and SKLDTH (no monster has it: lost souls die with FIRXPL)
SUBSTITUTED_SFX = {'DSNOWAY', 'DSSKLDTH', 'DSBOSPN', 'DSSECRET', 'DSSWTCHX', 'DSPPOPAI', 'DSPPODTH', 'DSPPOACT'}

def res_picture(path):
    """a picture in the VB's four shades (PNG: black, 1/3, 2/3, full; other
    values go to the nearest; transparent pixels stay so) as a VB picture"""
    w, h, rows = read_png(path, alpha=True)
    return vw.vbobj(w, h, [[None if c is None else (max(c) + 42) // 85 for c in r] for r in rows])

def msg_font(path, chars):
    """the text font (messages, help): a PNG of the glyphs in the four
    shades with their black outlines, left to right in the order of chars,
    a transparent column between two; 9 rows: outline only on rows 0 and 8,
    the fill on rows 1-7 (a capital's on 2-6). The lump keeps the fill
    only, the engine draws the outline around it: the first character's
    code, the number of characters, then a byte each: its width in columns
    (0: none), then a 16-bit little-endian word per column, 2 bits per row
    (rows 1-7 of the PNG, the top row in the low bits), the shade or 0
    where there is no fill"""
    w, h, rows = read_png(path, alpha=True)
    assert h == 9, '%s: 9 rows, not %d' % (path, h)
    px = [[None if c is None else (max(c) + 42) // 85 for c in r] for r in rows]
    glyphs, x = [], 0
    while x < w:
        if all(px[y][x] is None for y in range(h)):
            x += 1
            continue
        x0 = x
        while x < w and any(px[y][x] is not None for y in range(h)):
            x += 1
        fill = [x1 for x1 in range(x0, x) if any(px[y][x1] for y in range(h))]
        assert not any(px[y][x1] for y in (0, 8) for x1 in range(x0, x)), '%s: fill on row 0 or 8' % path
        glyphs.append([sum(px[y][x1] << (2 * (y - 1)) for y in range(1, 8) if px[y][x1])
                       for x1 in range(fill[0], fill[-1] + 1)])
    assert len(glyphs) == len(chars), '%s: %d glyphs for %d characters' % (path, len(glyphs), len(chars))
    first, last = min(map(ord, chars)), max(map(ord, chars))
    widths, data = bytearray(last - first + 1), bytearray()
    for c, g in sorted(zip(chars, glyphs), key=lambda cg: ord(cg[0])):
        widths[ord(c) - first] = len(g)
        for v in g:
            data += struct.pack('<H', v)
    return bytes([first, last - first + 1]) + bytes(widths) + bytes(data)

def data_sprite(path):
    """a sprite (PNG in the 16 grey levels, level x 17 or the nearest; a grAb
    chunk with its offsets; transparent pixels stay so) as the engine's
    header lump and its pixels"""
    w, h, rows = read_png(path, alpha=True)
    left, top = read_grab(path) or (w // 2, h)
    return sprite_lumps(w, h, left, top, [[None if c is None else min(15, (round(0.299*c[0] + 0.587*c[1] + 0.114*c[2]) + 8) // 17)
                                            for c in r] for r in rows])

def read_wav(path):
    """a PCM WAVE file (8 or 16 bits, any rate, channels mixed): (rate,
    samples on the unsigned 8-bit scale, as floats)"""
    import wave, array
    with wave.open(path) as f:
        rate, ch, sw = f.getframerate(), f.getnchannels(), f.getsampwidth()
        raw = f.readframes(f.getnframes())
    if sw == 1:
        v = [x - 128.0 for x in raw]
    elif sw == 2:
        a = array.array('h', raw)
        if sys.byteorder == 'big': a.byteswap()
        v = [x / 256.0 for x in a]
    else:
        raise SystemExit('%s: %d-bit WAVE not supported (8 or 16)' % (path, sw * 8))
    v = [sum(v[i:i + ch]) / ch + 128 for i in range(0, len(v), ch)]
    return rate, v

def res_sound(path):
    """a sound effect (WAVE) in the VB driver's format: an 8-bit mono WAVE at
    its rate holds the 4-bit levels as level x 16 and is taken as it is;
    any other is converted"""
    import wave
    with wave.open(path) as f:
        if (f.getsampwidth(), f.getnchannels(), f.getframerate()) == (1, 1, vw.SFX_RATE):
            return vw.vb_sfx([min(15, (b + 8) >> 4) for b in f.readframes(f.getnframes())])
    rate, smp = read_wav(path)
    return vw.vb_sfx(vw.vb_sfx_levels(smp, rate))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('res', help='Doom 32X Resurrection ROM (or its WAD): maps, textures, flats, skies')
    ap.add_argument('outwad')
    ap.add_argument('--content', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'content.json'),
                    help='list of the sprites, interface pictures and sound effects, paths relative to it; palette.png and greys.json beside it (default: data/content.json)')
    ap.add_argument('--demos', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'demos'),
                    help='folder of .sav files (the game\'s SRAM) with a recorded demo: DEMO1 ... in name order')
    ap.add_argument('--music', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'music'),
                    help='folder with the D_*.it modules (default: data/music); "" for no music')
    ap.add_argument('--zokumbsp', default='zokumbsp',
                    help='ZokumBSP executable, to rebuild the nodes (default: from PATH); "" for none')
    built = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build', 'salvador')
    ap.add_argument('--salvador', default=built if os.path.exists(built) else 'salvador',
                    help='salvador executable, the ZX0 packer (default: build/salvador, which make salvador builds, '
                         'else from PATH)')
    a = ap.parse_args()
    vw.SALVADOR = shutil.which(a.salvador)
    if not vw.SALVADOR:
        sys.exit('salvador (the ZX0 packer) not found: make salvador builds it, or pass --salvador')
    r = JagWad(extract_iwad(a.res))
    # data/: the interface pictures (PNG), sound effects (WAVE), sprites
    # (PNG, in S_START..S_END), palette and grey levels
    import json
    datadir = os.path.dirname(a.content)
    res, sprites, insprites = [], [], False
    for e in json.load(open(a.content)):
        if e.get('virtual'):
            if e['name'] in ('S_START', 'S_END'):
                insprites = e['name'] == 'S_START'
            else:
                res.append((e['name'], b''))
            continue
        if insprites and e.get('same'):
            # a frame shown with another's picture: its lumps point at it
            o = [s[0] for s in sprites].index(e['same'])
            sprites.append((e['name'], vw.Ref(e['same'], 0, len(sprites[o][1])), sprites[o][2], e['same']))
            continue
        path = os.path.join(datadir, e['filename'])
        if insprites:
            sprites.append((e['name'],) + data_sprite(path) + (None,))
        elif e.get('font'):
            res.append((e['name'], msg_font(path, e['font'])))
        elif e.get('plain'):
            # a picture without transparency at its own size (the alignment
            # screen's pieces), in the four shades
            w, h, px = read_png(path)
            res.append((e['name'], vw.vbpic(w, h, [[(max(c) + 42) // 85 for c in r] for r in px])))
        else:
            res.append((e['name'], res_sound(path) if path.lower().endswith('.wav') else res_picture(path)))
    out = vw.Out()

    w, h, px = read_png(os.path.join(datadir, 'palette.png'))
    playpal = bytes(c for row in px for rgb in row for c in rgb)
    assert len(playpal) == 768, 'palette.png: 16 x 16 colours'
    scale = json.load(open(os.path.join(datadir, 'greys.json')))
    out.add('PLAYPALS', playpal)
    out.add('VBCMAP16', b'')   # filled in once the images are read
    cmidx = len(out.lumps) - 1
    out.add('VBCMAP8', b'')
    # the interface pictures, in content.json's order (the engine counts
    # some from the first of a group)
    resnames = [nm for nm, _ in res]
    ds0, ds1 = resnames.index('DS_START'), resnames.index('DS_END')
    for nm, d in res[:ds0]:
        if nm in PACKED_GRAPHICS:
            pk = vw.Packed(d)
            if len(pk.data) < len(d):
                d = pk
        out.add(nm, d)

    # images: textures (column-major w x h, composites made plain), skies,
    # 64x64 flats, from Resurrection
    tex1, textures, skies = res_textures(r)
    tex1 = bytearray(tex1)
    texnames = texture_names(bytes(tex1))
    ntex = struct.unpack('<i', tex1[:4])[0]
    texofs = struct.unpack('<%di' % ntex, tex1[4:4 + 4*ntex])
    dims_names = [bytes(tex1[o:o+8]).rstrip(b'\0').upper().decode() for o in texofs]
    flats = res_flats(r)

    # maps: converted first, so that unused images can be left out
    pcmaps = []
    for num in sorted(MAPNAMES):
        mi = r.num(RESLUMP.get(num, 'MAP%02d' % num))
        assert [r.lumps[mi+1+q][0] for q in range(len(MAPLUMPS))] == MAPLUMPS, 'MAP%02d' % num
        pcmaps.append(('MAP%02d' % num, {ln: r.data(mi+1+q) for q, ln in enumerate(MAPLUMPS)}))
    zk = shutil.which(a.zokumbsp) if a.zokumbsp else None
    if zk:
        pcmaps = zokumbsp(zk, pcmaps)
    else:
        # Resurrection's own: SEGS, SSECTORS and NODES in d32xr's form
        # (big-endian; SSECTORS as seg counts), BLOCKMAP as on the PC
        print('ZokumBSP not found: maps keep Resurrection\'s nodes and blockmap')
        swap = lambda d: struct.pack('<%dH' % (len(d)//2), *struct.unpack('>%dH' % (len(d)//2), d))
        for mn, lumps in pcmaps:
            lumps['SEGS'], lumps['NODES'] = swap(lumps['SEGS']), swap(lumps['NODES'])
            counts = struct.unpack('>%dh' % (len(lumps['SSECTORS'])//2), lumps['SSECTORS'])
            ss, first = bytearray(), 0
            for c in counts:
                ss += struct.pack('<hh', c, first); first += c
            lumps['SSECTORS'] = bytes(ss)
            lumps['compact'] = True
    for mn, lumps in pcmaps:
        lumps['BLOCKMAP'] = share_tails(lumps['BLOCKMAP'])
    flatnames = [nm.encode().upper() for nm, _ in flats]
    maps, used_tex, used_flat = [], set(), set()
    sounds_used, sprnames, switches, anims = engine_names()
    switch_tex = {nm.upper().encode() for pair in switches for nm in pair}
    for mn, lumps in pcmaps:
        maps.append(int(mn[3:]))
        # the engine's formats
        verts = [struct.unpack('<hh', lumps['VERTEXES'][p:p+4]) for p in range(0, len(lumps['VERTEXES']), 4)]
        if not lumps.pop('compact', False):
            lumps['SEGS'] = vb_segs(lumps['SEGS'])
            lumps['NODES'] = vb_nodes(lumps['NODES'], verts)
        # R_RenderBSPNode's stack (MAXBSPDEPTH)
        assert bsp_depth(lumps['NODES']) <= 128, '%s: BSP tree deeper than 128 levels' % mn
        lumps['REJECT'] = vb_reject(lumps['REJECT'], len(lumps['SECTORS']) // 26)
        lumps['LINEDEFS'], lumps['SIDEDEFS'] = vb_lines_sides(lumps['LINEDEFS'], lumps['SIDEDEFS'], texnames,
                                                              lumps['SECTORS'], switch_tex)
        lumps['SECTORS'] = vb_sectors(lumps['SECTORS'], flatnames)
        for q in range(0, len(lumps['SIDEDEFS']), 12):
            used_tex.update(struct.unpack('<HHH', lumps['SIDEDEFS'][q+6:q+12]))
        for q in range(0, len(lumps['SECTORS']), 10):
            used_flat.update(lumps['SECTORS'][q+6:q+8])
    sky_of = lambda num: 'SKY1' if num <= 8 or num == 25 else 'SKY2' if num <= 15 or num == 26 else 'SKY3'

    sprites = [x for x in sprites if x[0][:4] in sprnames]
    used_tn, used_fn = used_images(texnames, flatnames, used_tex, used_flat, switches, anims)
    used_skies = sorted({sky_of(num) for num in maps})
    assert not used_tn & set(skies), 'a sky used as a wall texture'
    textures_all = set(textures)
    textures = {nm: d for nm, d in textures.items() if nm in used_tn}
    if DOORLESS:
        print('manual door specials dropped from one-sided lines: %d' % DOORLESS['lines'])
    if MISSING:
        print('upper/lower textures taken from a neighbour: %s' % ', '.join(
            '%s %d' % ('"-" showing' if nm == '-' else nm, c) for nm, c in sorted(MISSING.items())))
    nodata = sorted(t for t in used_tn if t not in textures and t in dims_names[1:])
    if nodata:
        print('warning: textures used but without texels: %s' % ' '.join(nodata))
    print('left out as unused: textures %s, flats %s' % (
        ' '.join(sorted(set(dims_names) - used_tn)), ' '.join(nm for nm, _ in flats if nm not in used_fn)))

    # the 16 grey levels (data/greys.json) and their shade tables
    grey = grey_map(r.data(r.num('PLAYPALS'))[:768], scale)
    cm = vbcmap(scale['dither'])
    out.lumps[cmidx] = ('VBCMAP16', cm)
    out.lumps[cmidx + 1] = ('VBCMAP8', bytes((e & 15) | (((e >> 8) & 15) << 4)
                                             for e in struct.unpack('<%dH' % (len(cm)//2), cm)))
    tg = bytes.maketrans(bytes(range(256)), bytes(grey))

    # textures: the lane goes in TEXTURE1's unused columndirectory field
    timg = {nm: d.translate(tg) for nm, d in textures.items()}
    tplace = place_in_lanes(timg)
    tpool = nibble_pool(timg, tplace)
    for o in texofs:
        nm = tex1[o:o+8].rstrip(b'\0').upper().decode()
        w, h = struct.unpack('<hh', tex1[o+12:o+16])
        if nm not in tplace:
            continue
        ln, off = tplace[nm]
        struct.pack_into('<i', tex1, o + 16, ln)
    # read once, at start-up (R_InitTextures, unpacked into the back buffer
    # by W_GetLumpData): stored ZX0-packed
    out.add('TEXTURE1', vw.Packed(bytes(tex1)))
    out.add('TEXPOOL', tpool)
    out.add('T_START')
    for nm in dims_names:
        # a texture with texels has a lump; an unused one keeps its number
        # but has no texels
        if nm in timg:
            out.add(nm, vw.Ref('TEXPOOL', tplace[nm][1], len(timg[nm])))
        elif nm in textures_all:
            out.add(nm, vw.Ref('TEXPOOL', 0, 0))
    out.add('T_END')

    # skies: lumps of their own, in screen form (sky_screen)
    for nm in used_skies:
        out.add(nm, sky_screen(skies[nm].translate(tg), scale['dither'][0]))

    # flats: flat n is in lane n & 1 (the engine knows it from the number);
    # the k-th used even flat shares a block with the k-th used odd one
    fimg = {n: d.translate(tg) for n, (nm, d) in enumerate(flats) if nm in used_fn}
    fplace, nxt = {}, [0, 0]
    for n in sorted(fimg):
        assert len(fimg[n]) == 4096
        fplace[n] = (n & 1, nxt[n & 1] * 4096)
        nxt[n & 1] += 1
    out.add('FLATPOOL', nibble_pool(fimg, fplace))
    out.add('F_START')
    for n, (nm, d) in enumerate(flats):
        out.add(nm, vw.Ref('FLATPOOL', fplace[n][1], 4096) if n in fplace else vw.Ref('FLATPOOL', 0, 0))
    out.add('F_END')

    # sprites: POFFSETS gives each sprite's pixels' place in the pool, then
    # (after all the places) their length, with the lane in bit 15; both
    # little-endian, as the directory
    simg = {n: p for n, (_, _, p, same) in enumerate(sprites) if same is None}
    splace = place_in_lanes(simg)
    index = {s[0]: n for n, s in enumerate(sprites)}
    for n, (_, _, _, same) in enumerate(sprites):
        if same is not None:
            splace[n] = splace[index[same]]
    out.add('SPRPOOL', nibble_pool(simg, {n: splace[n] for n in simg}))
    out.add('POFFSETS', b'\0' * (6 * len(sprites)))
    pidx = len(out.lumps) - 1
    out.add('S_START')
    for n, (nm, hdr, p, _) in enumerate(sprites):
        out.add(nm, hdr)
    out.add('S_END')
    nspr = len(sprites)


    # the title screen: 760 of its frames (25 a second: 30 s), the fire
    # for 470 60 Hz tics (7.8 s, as Resurrection's)
    mapinfo = ['gameinfo\n{\n    borderFlat = "FLOOR7_2"\n    titleTime = 760\n    titlePage = "M_DOOM"\n'
               '    stopFireTime = 470\n'
               '    endText = "%s"\n    endShowCast = 1\n}\n' % ENDTEXT]
    for mn, lumps in pcmaps:
        out.add(mn)
        for ln in MAPLUMPS:
            d = lumps[ln]
            if ln in PACKED_MAPLUMPS and d:
                pk = vw.Packed(d)
                if len(pk.data) < len(d):
                    d = pk
            out.add(ln, d)
    for num in maps:
        nx, sn = MAPNEXT.get(num, (num+1, None))
        sky = sky_of(num)
        e = 'map "MAP%02d" "%s"\n{\n    sky = "%s"\n' % (num, MAPNAMES.get(num, 'MAP%02d' % num), sky)
        if nx in maps: e += '    next = "MAP%02d"\n' % nx
        if sn in maps: e += '    secretnext = "MAP%02d"\n' % sn
        if num in INTERTEXT: e += '    intermissionText = "%s"\n' % INTERTEXT[num]
        e += '    mapnumber = %d\n' % num
        if num in MAPSPECIAL: e += '    %s\n' % MAPSPECIAL[num]
        e += '}\n'
        mapinfo.append(e)
    # read once, at start-up (G_LoadMaplist): stored ZX0-packed
    out.add('DMAPINFO', vw.Packed(''.join(mapinfo).encode()))

    # the attract demos (DEMO1 ...), from SRAM saves of the secret recording
    # (vbsave.c): skill, map, then a tic's buttons, little-endian words;
    # ZX0-packed (unpacked into the zone to play)
    ndemos = 0
    for f in sorted(os.listdir(a.demos)) if os.path.isdir(a.demos) else []:
        if not f.lower().endswith('.sav'):
            continue
        s = open(os.path.join(a.demos, f), 'rb').read()[2048:]
        if s[:3] != b'DM\x01':
            sys.exit('%s: no recorded demo' % f)
        words = [s[3], s[4]]
        for k in range(s[5] | s[6] << 8):
            run = s[8 + k * 5:13 + k * 5]
            words += [struct.unpack('<I', run[:4])[0]] * run[4]
        ndemos += 1
        out.add('DEMO%d' % ndemos, vw.Packed(struct.pack('<%dI' % len(words), *words)))
    print('demos: %d' % ndemos)

    # sound effects (data/sounds), as content.json lists them
    out.add('DS_START')
    sbytes = 0
    for nm, d in res[ds0 + 1:ds1]:
        if nm not in sounds_used:
            raise SystemExit('%s: %s is not a sound the game has' % (a.content, nm))
        out.add(nm, d)
        sbytes += len(d)
    out.add('DS_END')

    # music: Impulse Tracker modules replayed on the PC, stored as VSU
    # register streams (tools/it2vb.py); a song the same as an earlier one
    # points at it; waves shared by all songs
    if a.music and os.path.isdir(a.music):
        import it2vb
        names = ['D_E1M%d' % i for i in range(1, 10)] + ['D_E2M%d' % i for i in (1, 2, 3, 4, 6, 7, 8, 9)] + \
                ['D_E3M2', 'D_E3M3', 'D_E3M8', 'D_INTER', 'D_INTRO', 'D_VICTOR']
        songs = []
        for nm in names:
            path = os.path.join(a.music, nm + '.it')
            if os.path.exists(path):
                m = it2vb.load_it(path); m['lump'] = nm; songs.append(m)
        if songs:
            waves, assign = it2vb.make_waves(songs)
            out.add('MUSWAVES', bytes(sum(waves, [])))
            mbytes, seen = 0, {}
            for m in songs:
                insmode = bool(m['flags'] & 4)
                def wave_of_ins(s, m=m, insmode=insmode):
                    return 1 + assign.get((m['lump'], s['ins'] if insmode else s['smp']), 0)
                frames, lp = it2vb.song_frames(m, wave_of_ins)
                data = it2vb.encode(frames, lp)
                if data in seen:            # the same as an earlier song (D_INTER is E2M3)
                    out.add(m['lump'], vw.Ref(seen[data], 0, len(data)))
                else:
                    seen[data] = m['lump']
                    out.add(m['lump'], data); mbytes += len(data)
            print('music: %d songs, %d bytes' % (len(songs), mbytes))
    print('sound effects: %d, %d bytes' % (ds1 - ds0 - 1, sbytes))

    places = out.layout()
    pool = places[pidx - 1][0]
    poff = bytearray(); lens = bytearray()
    for n, (_, _, p, _) in enumerate(sprites):
        ln, off = splace[n]
        assert len(p) < 0x8000
        poff += vw.le32(pool + off)
        lens += vw.ule16(len(p) | (ln << 15))
    out.lumps[pidx] = ('POFFSETS', bytes(poff + lens))
    size = out.write(a.outwad)
    print('%s: %d lumps, %d bytes, maps %s, %d sprites' % (a.outwad, len(out.lumps), size, maps, nspr))

if __name__ == '__main__':
    main()
