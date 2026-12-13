#!/usr/bin/env python3
"""
mk32xvbwad.py - build the Virtual Boy Doom WAD from the IWAD inside the
Doom 32X ROM (maps, textures, flats, sky, sprites, palettes), converted
to the layout the d32xr engine expects:

  * LZSS lumps decompressed (ROM space is cheap, RAM is not)
  * textures, flats and sprite pixels reduced to 16 grey levels and stored
    two images per byte (TEXPOOL, FLATPOOL, SPRPOOL), with shade tables for
    either nibble (VBCMAP16, VBCMAP8)
  * VERTEXES / NODES converted from Jaguar big-endian fixed to PC shorts
  * Jaguar sprite headers rewritten to d32xr posts, S_START/S_END + POFFSETS
  * maps rebuilt by ZokumBSP when it is found (smaller blockmaps); sidedefs
    with texture numbers and shared where equal, sectors with flat numbers,
    linedefs with byte-sized fields

The 32X IWAD has no status bar, menu graphics or sound effects (the 32X
version keeps them on the 68000 side). They come from Doom 32X
Resurrection, converted by mkres.py and stored in data/graphics (PNG) and
data/sounds (WAVE); data/content.json lists them, and the title picture
(data/graphics/m_title.png and m_title_r.png, left and right eye), in the
engine's order. Music: data/music.

usage: mk32xvbwad.py doom32x.32x out.wad
"""
import sys, struct, argparse, os, collections, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from jagwad import JagWad
import vbwad as vw
from pngread import read_png

MAPNAMES = {1: "Hangar", 2: "Plant", 3: "Toxin Refinery", 4: "Command Control",
    5: "Phobos Lab", 6: "Central Processing", 7: "Computer Station",
    8: "Phobos Anomaly", 9: "Deimos Anomaly", 10: "Containment Area",
    11: "Refinery", 12: "Deimos Lab", 13: "Command Center",
    14: "Halls of the Damned", 15: "Spawning Vats", 23: "Fortress of Mystery",
    24: "Military Base"}
MAPNEXT = {3: (4, 24), 13: (14, 23), 15: (1, None), 23: (14, None), 24: (4, None)}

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

def jag_sprite_to_d32x(hdr):
    w, h, left, top = struct.unpack('>hhhh', hdr[:8])
    out = bytearray(vw.be16(w) + vw.be16(left) + vw.be16(top))
    cpos = len(out); out += b'\0\0' * w
    for x in range(w):
        ofs = struct.unpack('>H', hdr[8+2*x:10+2*x])[0]
        struct.pack_into('>H', out, cpos + 2*x, len(out))
        posts = []
        while True:
            td, ln = hdr[ofs], hdr[ofs+1]
            if td == 0xff: break
            dofs = struct.unpack('>H', hdr[ofs+2:ofs+4])[0]
            k = 0
            while k < ln:
                n = min(128, ln - k)
                posts.append([td + k, n - 1, dofs + k])
                k += n
            ofs += 4
        # the engine stops at the post whose length has bit 7 set, so only
        # an empty column needs the 0xff terminator
        if posts:
            posts[-1][1] |= 0x80
        for td, ln, dofs in posts:
            out += bytes([td, ln]) + vw.ube16(dofs)
        if not posts:
            out += b'\xff\0\0\0'
    return bytes(out)


# ---------------------------------------------------------------------------
# images: 16 grey levels, two images per byte

GREY_LEVELS = 16

def dither_level(lum, row):
    """the 0..12 brightness (2x2 dither of 4 shades) of a colour of
    luminance lum at light row 0..31, or 32 = invulnerability"""
    l = 1.0 - lum if row == 32 else lum * (32 - row) / 32.0
    return max(0, min(12, int(round(l * 12))))

def grey_levels(pal, use, gamma=0.75):
    """Map the palette onto 16 grey levels. A colour's brightness on screen
    at any light row depends only on its luminance, so the grey levels are
    runs of the used colours sorted by luminance, chosen by dynamic
    programming to move the fewest (texel, light row) pairs to another
    dither level (about 6%, by one step). use: texel count per palette index.
    Returns (grey level of each palette index, dither level [row][grey])."""
    lum = [((0.299*pal[i*3] + 0.587*pal[i*3+1] + 0.114*pal[i*3+2]) / 255.0) ** gamma
           for i in range(256)]
    weight = collections.defaultdict(int)
    for i, c in use.items():
        weight[lum[i]] += c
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
    # every palette index, used or not, to the run nearest its luminance
    def grey(x):
        return min(range(k), key=lambda g: 0 if ls[runs[g][0]] <= x <= ls[runs[g][1] - 1]
                   else min(abs(x - ls[runs[g][0]]), abs(x - ls[runs[g][1] - 1])))
    grey_of = [grey(lum[i]) for i in range(256)]
    moved = dp[k][n] / (sum(weight.values()) * 33)
    return grey_of, lev, moved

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
# ROM-ready level data for the VB engine: the engine points straight at
# these lumps instead of copying them into the zone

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

def texture1_with_dummy(tex1):
    """TEXTURE1 with a dummy texture first. Texture number 0 is "no texture"
    (sidedefs, R_TextureNumForName), so PC Doom's TEXTURE1 starts with
    AASTINKY; the 32X's starts with a real one, ASH01, whose walls (MAP15)
    would never be drawn. Every texture moves up one, its patch numbers (the
    textures it is made of) too. R_InitTextures gives texture 0 texture 1's
    data, as it does with the dummy in a PC WAD"""
    n = struct.unpack('<i', tex1[:4])[0]
    offs = struct.unpack('<%di' % n, tex1[4:4 + 4*n])
    entries = [struct.pack('<8sihhih', b'AASTINKY', 0, 64, 128, 0, 0) + bytes(2)]
    for o in offs:
        pc = struct.unpack('<h', tex1[o+20:o+22])[0]
        e = bytearray(tex1[o:o + 22 + 10*pc])
        for q in range(pc):
            pn = struct.unpack_from('<h', e, 22 + 10*q + 4)[0]
            struct.pack_into('<h', e, 22 + 10*q + 4, pn + 1)
        entries.append(bytes(e) + bytes(-len(e) & 3))   # word-aligned for the V810
    out = bytearray(struct.pack('<i', n + 1))
    pos = 4 + 4 * (n + 1)
    for e in entries:
        out += struct.pack('<i', pos); pos += len(e)
    return bytes(out + b''.join(entries))

def texture_names(tex1):
    """TEXTURE1's names in order, upper-cased as R_InitTextures keeps them"""
    n = struct.unpack('<i', tex1[:4])[0]
    offs = struct.unpack('<%di' % n, tex1[4:4 + 4*n])
    return [tex1[o:o+8].upper() for o in offs]

NOTEX = collections.Counter()  # for the build's report: names the 32X lacks, one-sided walls with "-"

def vb_sides(d, texnames, onesided=()):
    """30-byte sidedefs (three 8-character texture names) -> 10 bytes with
    texture numbers, looked up as R_TextureNumForName does. "-" and unknown
    names (PC textures the 32X dropped) are texture 0, which the 32X draws
    like any other: its first texture, ASH01, wherever the wall part shows.
    d32xr draws no texture 0 (texture1_with_dummy), so those parts get
    ASH01's number: upper and lower textures (drawn only where the heights
    differ) and the middle texture of one-sided lines (sidedef numbers in
    onesided). Two-sided middle textures keep 0: the 32X draws none"""
    num = {nm: i for i, nm in reversed(list(enumerate(texnames)))}
    assert len(texnames) <= 256
    tex0 = 1 if texnames[0].rstrip(b'\0') == b'AASTINKY' else 0   # the 32X's texture 0
    def tex(nm, drawn):
        name = nm.split(b'\0')[0].upper()
        t = 0 if nm[:1] == b'-' else num.get(name.ljust(8, b'\0'), 0)
        if t == 0 and drawn:
            if nm[:1] != b'-':
                NOTEX[name.decode()] += 1
            elif drawn == 'mid':
                NOTEX['-'] += 1
            return tex0
        return t
    o = bytearray()
    for k, p in enumerate(range(0, len(d), 30)):
        xoff, yoff = struct.unpack('<hh', d[p:p+4])
        top, bot, mid = d[p+4:p+12], d[p+12:p+20], d[p+20:p+28]
        sec, = struct.unpack('<h', d[p+28:p+30])
        o += struct.pack('<hhhBBBx', xoff, yoff, sec, tex(top, True), tex(bot, True), tex(mid, 'mid' if k in onesided else False))
    return bytes(o)

def vb_lines_sides(lines, sides, texnames):
    """LINEDEFS (14 bytes) -> 12: v1, v2, sidenum[2], then flags (the engine
    keeps the low byte), special and tag as bytes. Sidedefs that are the same
    after vb_sides are shared, except those of special lines (switches and
    scrollers change theirs while playing); unused ones are dropped."""
    onesided = set()
    for p in range(0, len(lines), 14):
        s0, s1 = struct.unpack('<hh', lines[p+10:p+14])
        if s1 < 0 and s0 >= 0:
            onesided.add(s0)
    sd = vb_sides(sides, texnames, onesided)
    rec = [sd[p:p+10] for p in range(0, len(sd), 10)]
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

def title_lump(path, path_r=None):
    """the title picture: the screen's 384 x 224 pixels in its four shades,
    with path_r a second picture for the right eye (3D). A wider or taller
    picture loses its sides or top and bottom equally, a smaller one gets a
    black border; a pixel's shade is its brightest channel, to the nearest
    of black, 1/3, 2/3 and full"""
    SW, SH = 384, 224
    def shades(path):
        w, h, px = read_png(path)
        if (w, h) != (SW, SH):
            print('title picture: %d x %d, %s to the screen\'s %d x %d' % (w, h,
                  'cut' if w >= SW and h >= SH else 'fitted', SW, SH))
        x0, y0 = (w - SW) // 2, (h - SH) // 2
        return [[((max(px[y + y0][x + x0]) + 42) // 85 if 0 <= x + x0 < w and 0 <= y + y0 < h else 0)
                 for x in range(SW)] for y in range(SH)]
    return vw.vbpic(SW, SH, shades(path), shades(path_r) if path_r else None)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom', help='Doom 32X ROM (or its IWAD): maps, textures, flats, sprites, palette')
    ap.add_argument('outwad')
    ap.add_argument('--content', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'content.json'),
                    help='list of the interface pictures and sound effects, paths relative to it (default: data/content.json)')
    ap.add_argument('--music', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'music'),
                    help='folder with the D_*.it modules (default: data/music); "" for no music')
    ap.add_argument('--title', nargs='+', metavar='PNG',
                    help='another title picture, a PNG in four shades; two for the left and right eye (default: content.json\'s M_TITLE)')
    ap.add_argument('--zokumbsp', default='zokumbsp',
                    help='ZokumBSP executable for smaller maps (default: from PATH); "" for none')
    a = ap.parse_args()
    j = JagWad(extract_iwad(a.rom))
    # the interface pictures (PNG) and sound effects (WAVE)
    import json
    res = []
    for e in json.load(open(a.content)):
        if e.get('virtual'):
            res.append((e['name'], b''))
            continue
        path = os.path.join(os.path.dirname(a.content), e['filename'])
        if e['name'] == 'M_TITLE':
            right = e.get('right') and os.path.join(os.path.dirname(a.content), e['right'])
            res.append((e['name'], title_lump(*(a.title or [path, right]))))
        else:
            res.append((e['name'], res_sound(path) if path.lower().endswith('.wav') else res_picture(path)))
    out = vw.Out()

    out.add('PLAYPALS', j.data(j.num('PLAYPALS')))
    out.add('VBCMAP16', b'')   # filled in once the images are read
    cmidx = len(out.lumps) - 1
    out.add('VBCMAP8', b'')
    # the interface pictures and the title, in content.json's order (the
    # engine counts some from the first of a group)
    resnames = [nm for nm, _ in res]
    ds0, ds1 = resnames.index('DS_START'), resnames.index('DS_END')
    for nm, d in res[:ds0]:
        out.add(nm, d)

    # images: textures (column-major w x h; the 320 bytes the 32X lumps
    # carry after the texels are not used), 64x64 flats, sprite pixels
    ts, te = j.num('T_START'), j.num('T_END')
    tex1 = bytearray(texture1_with_dummy(j.data(j.num('TEXTURE1'))))
    texnames = texture_names(bytes(tex1))
    ntex = struct.unpack('<i', tex1[:4])[0]
    texofs = struct.unpack('<%di' % ntex, tex1[4:4 + 4*ntex])
    dims = {bytes(tex1[o:o+8]).upper(): struct.unpack('<hh', tex1[o+12:o+16]) for o in texofs}
    dims_names = [bytes(tex1[o:o+8]).rstrip(b'\0').upper().decode() for o in texofs]
    textures = {}
    for k in range(ts+1, te):
        nm = j.lumps[k][0]
        w, h = dims[nm.encode().ljust(8, b'\0')]
        textures[nm] = j.data(k)[:w*h]
    fs, fe = j.num('F_START'), j.num('F_END')
    flats = [(j.lumps[k][0], j.data(k)) for k in range(fs+1, fe)]
    sprites = []        # sprites: everything before T_START, header + '.' pixel lump
    k = 0
    while k < ts:
        nm = j.lumps[k][0]
        if nm == '.' or k+1 >= ts or j.lumps[k+1][0] != '.':
            k += 1; continue
        sprites.append((nm, jag_sprite_to_d32x(j.data(k)), j.data(k+1)))
        k += 2

    # maps: converted first, so that unused images can be left out
    mi = j.num('MAP01')
    pcmaps = []         # the 32X maps in PC format
    while mi >= 0:
        lumps = {}
        for q, ln in enumerate(MAPLUMPS):
            assert j.lumps[mi+1+q][0] == ln
            d = j.data(mi+1+q)
            if ln == 'VERTEXES':
                vv = struct.unpack('>%di' % (len(d)//4), d)
                d = struct.pack('<%dh' % len(vv), *[v >> 16 for v in vv])
            elif ln == 'NODES':
                o = bytearray()
                for p in range(0, len(d), 56):
                    f = struct.unpack('>12i2i', d[p:p+56])
                    o += struct.pack('<4h', *[v >> 16 for v in f[:4]])
                    o += struct.pack('<8h', *[v >> 16 for v in f[4:12]])
                    o += struct.pack('<2H', f[12] & 0xffff, f[13] & 0xffff)
                d = bytes(o)
            elif ln == 'BLOCKMAP':
                d = struct.pack('<%dh' % (len(d)//2), *struct.unpack('>%dh' % (len(d)//2), d))
            lumps[ln] = d
        pcmaps.append((j.lumps[mi][0], lumps))
        mi = next((x for x in range(mi+11, len(j.lumps)) if j.lumps[x][0].startswith('MAP')), -1)
    zk = shutil.which(a.zokumbsp) if a.zokumbsp else None
    if zk:
        pcmaps = zokumbsp(zk, pcmaps)
    else:
        print('ZokumBSP not found: maps keep the 32X nodes and blockmap')
    flatnames = [nm.encode().upper() for nm, _ in flats]
    maps, used_tex, used_flat = [], set(), set()
    for mn, lumps in pcmaps:
        maps.append(int(mn[3:]))
        # ROM-ready formats
        verts = [struct.unpack('<hh', lumps['VERTEXES'][p:p+4]) for p in range(0, len(lumps['VERTEXES']), 4)]
        lumps['SEGS'] = vb_segs(lumps['SEGS'])
        lumps['NODES'] = vb_nodes(lumps['NODES'], verts)
        lumps['REJECT'] = vb_reject(lumps['REJECT'], len(lumps['SECTORS']) // 26)
        lumps['LINEDEFS'], lumps['SIDEDEFS'] = vb_lines_sides(lumps['LINEDEFS'], lumps['SIDEDEFS'], texnames)
        lumps['SECTORS'] = vb_sectors(lumps['SECTORS'], flatnames)
        for q in range(0, len(lumps['SIDEDEFS']), 10):
            used_tex.update(lumps['SIDEDEFS'][q+6:q+9])
        for q in range(0, len(lumps['SECTORS']), 10):
            used_flat.update(lumps['SECTORS'][q+6:q+8])
    sky_of = lambda num: 'SKY1' if num <= 8 or num == 24 else 'SKY2' if num <= 15 or num == 23 else 'SKY3'
    sounds_used, sprnames, switches, anims = engine_names()
    sprites = [x for x in sprites if x[0][:4] in sprnames]
    used_tn, used_fn = used_images(texnames, flatnames, used_tex, used_flat, switches, anims)
    used_tn |= {sky_of(num) for num in maps}
    textures = {nm: d for nm, d in textures.items() if nm in used_tn}
    if NOTEX:
        print('wall textures shown as ASH01, as on the 32X (its texture 0): %s' % ', '.join(
            '%s %d' % ('one-sided "-"' if nm == '-' else nm, c) for nm, c in sorted(NOTEX.items())))
    print('left out as unused: textures %s, flats %s' % (
        ' '.join(sorted(set(dims_names) - used_tn)), ' '.join(nm for nm, _ in flats if nm not in used_fn)))

    use = collections.Counter()
    for d in list(textures.values()) + [d for nm, d in flats if nm in used_fn] + [p for _, _, p in sprites]:
        use.update(d)
    grey, lev, moved = grey_levels(j.data(j.num('PLAYPALS')), use)
    cm = vbcmap(lev)
    out.lumps[cmidx] = ('VBCMAP16', cm)
    out.lumps[cmidx + 1] = ('VBCMAP8', bytes((e & 15) | (((e >> 8) & 15) << 4)
                                             for e in struct.unpack('<%dH' % (len(cm)//2), cm)))
    print('16 grey levels: %.1f%% of texel x light pairs one dither step off' % (100 * moved))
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
        # R_SkipJagObjHeader must not take the texels for a header
        hw, hh, hd = struct.unpack('>hhh', tpool[off:off+6])
        assert not (hd in (2, 3) and ((hw, hh) == (w, h) or (hh == 128 and hw in (256, 512, 1024)))), nm
    out.add('TEXTURE1', bytes(tex1))
    out.add('TEXPOOL', tpool)
    out.add('T_START')
    for k in range(ts+1, te):
        nm = j.lumps[k][0]
        # an unused texture keeps its number but has no texels
        out.add(nm, vw.Ref('TEXPOOL', tplace[nm][1], len(timg[nm])) if nm in timg else vw.Ref('TEXPOOL', 0, 0))
    out.add('T_END')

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

    # sprites: POFFSETS gives each header and pixel lump its pixels' place
    # in the pool and length, with the lane in bit 15 of the length
    simg = {n: p.translate(tg) for n, (_, _, p) in enumerate(sprites)}
    splace = place_in_lanes(simg)
    out.add('SPRPOOL', nibble_pool(simg, splace))
    out.add('POFFSETS', b'\0' * (12 * len(sprites)))
    pidx = len(out.lumps) - 1
    out.add('S_START')
    for n, (nm, hdr, p) in enumerate(sprites):
        out.add(nm, hdr)
        out.add('.' + nm[:7].lower(), vw.Ref('SPRPOOL', splace[n][1], len(p)))
    out.add('S_END')
    nspr = len(sprites)


    mapinfo = ['gameinfo\n{\n    borderFlat = "FLOOR7_2"\n    titleTime = 1000\n    titlePage = "M_TITLE"\n}\n']
    for mn, lumps in pcmaps:
        out.add(mn)
        for ln in MAPLUMPS:
            out.add(ln, lumps[ln])
    for num in maps:
        nx, sn = MAPNEXT.get(num, (num+1, None))
        sky = sky_of(num)
        e = 'map "MAP%02d" "%s"\n{\n    sky = "%s"\n    next = "MAP%02d"\n' % (num, MAPNAMES.get(num, 'MAP%02d' % num), sky, nx)
        if sn: e += '    secretnext = "MAP%02d"\n' % sn
        e += '    mapnumber = %d\n}\n' % num
        mapinfo.append(e)
    out.add('DMAPINFO', ''.join(mapinfo).encode())

    # sound effects: id's originals
    out.add('DS_START')
    sbytes = 0
    for nm, d in res[ds0 + 1:ds1]:
        if nm not in sounds_used:
            raise SystemExit('%s: %s is not a sound the game has' % (a.content, nm))
        out.add(nm, d)
        sbytes += len(d)
    out.add('DS_END')

    # music: Impulse Tracker modules replayed on host, stored as VSU register
    # streams (tools/it2vb.py); waves shared by all songs
    if a.music and os.path.isdir(a.music):
        import it2vb
        names = ['D_E1M%d' % i for i in range(1, 10)] + ['D_E2M%d' % i for i in (1, 2, 3, 4, 6, 7, 9)] + \
                ['D_INTER', 'D_INTRO', 'D_VICTOR']
        songs = []
        for nm in names:
            path = os.path.join(a.music, nm + '.it')
            if os.path.exists(path):
                m = it2vb.load_it(path); m['lump'] = nm; songs.append(m)
        if songs:
            waves, assign = it2vb.make_waves(songs)
            out.add('MUSWAVES', bytes(sum(waves, [])))
            mbytes = 0
            for m in songs:
                insmode = bool(m['flags'] & 4)
                def wave_of_ins(s, m=m, insmode=insmode):
                    return 1 + assign.get((m['name'], s['ins'] if insmode else s['smp']), 0)
                frames, lp = it2vb.song_frames(m, wave_of_ins)
                data = it2vb.encode(frames, lp)
                out.add(m['lump'], data); mbytes += len(data)
            print('music: %d songs, %d bytes' % (len(songs), mbytes))
    print('sound effects: %d, %d bytes' % (ds1 - ds0 - 1, sbytes))

    places = out.layout()
    pool = places[pidx - 1][0]
    poff = bytearray(); lens = bytearray()
    for n, (_, _, p) in enumerate(sprites):
        ln, off = splace[n]
        assert len(p) < 0x8000
        poff += vw.be32(pool + off) * 2
        lens += vw.ube16(len(p) | (ln << 15)) * 2
    out.lumps[pidx] = ('POFFSETS', bytes(poff + lens))
    size = out.write(a.outwad)
    print('%s: %d lumps, %d bytes, maps %s, %d sprites' % (a.outwad, len(out.lumps), size, maps, nspr))

if __name__ == '__main__':
    main()
