"""
vbwad.py - for mk32xvbwad.py and mkres.py: the WAD writer (big-endian, as
the engine reads it), the LZSS packer, the Virtual Boy picture formats and
the sound effect conversion.
"""
import os, struct

def be16(v): return struct.pack('>h', v)
def ube16(v): return struct.pack('>H', v)
def be32(v): return struct.pack('>i', v)

class Ref:
    """a lump whose data is a range of another lump (a pool)"""
    def __init__(self, pool, offset, size):
        self.pool, self.offset, self.size = pool, offset, size

def lzss_pack(data, window=4096, end=True):
    """LZSS as engine/liblzss reads it: a flag byte for every 8 items, low
    bit first, 1 for a match: 2 bytes, distance - 1 in the top 12 bits and
    length - 1 (2..16) in the low 4; a match of length 1 ends the stream
    (end=False leaves it out). Optimal parse, distances up to window."""
    n = len(data)
    heads, prev = {}, [0] * n
    best = [None] * n           # (length, distance) candidates per position
    for i in range(n):
        cands = []
        if i + 1 < n:
            key = data[i:i+2]
            j = heads.get(key, -1)
            longest, tries = 1, 0
            while j >= 0 and i - j <= window and tries < 256:
                l = 2
                while l < 16 and i + l < n and data[j + l] == data[i + l]:
                    l += 1
                if l > longest:
                    cands.append((l, i - j)); longest = l
                    if l == 16: break
                j = prev[j]; tries += 1
            prev[i] = heads.get(key, -1); heads[key] = i
        best[i] = cands
    # cost in bits from each position to the end, then walk it
    cost = [0] * (n + 1); step = [None] * n
    for i in range(n - 1, -1, -1):
        c, s = 9 + cost[i + 1], None
        lo = 2
        for l, dist in best[i]:          # every length up to l at this distance
            for k in range(lo, l + 1):
                if 17 + cost[i + k] < c:
                    c, s = 17 + cost[i + k], (k, dist)
            lo = l + 1
        cost[i], step[i] = c, s
    out, flags, items, fpos = bytearray(), 0, 0, 0
    def item(bit, b):
        nonlocal flags, items, fpos
        if items == 0:
            fpos = len(out); out.append(0)
        out[fpos] |= bit << items
        out.extend(b)
        items = (items + 1) & 7
    i = 0
    while i < n:
        if step[i]:
            l, dist = step[i]
            item(1, bytes([(dist - 1) >> 4, ((dist - 1) & 15) << 4 | (l - 1)]))
            i += l
        else:
            item(0, data[i:i+1]); i += 1
    if end:
        item(1, b'\0\0')
    return bytes(out)

class Packed:
    """a lump stored LZSS-packed: the engine (W_GetLumpData, W_ReadLump)
    unpacks lumps whose name has bit 7 set on its first letter; the
    directory gives the unpacked size"""
    def __init__(self, data):
        self.data, self.size = lzss_pack(data), len(data)

class Out:
    def __init__(self):
        self.lumps = []   # (name, bytes, Packed or Ref); b'' for a marker
    def add(self, name, data=b''):
        self.lumps.append((name, data))
    def layout(self):
        """(file position, size) of every lump"""
        pos, places, pools = 12, [], {}
        for name, data in self.lumps:
            if isinstance(data, Ref):
                places.append(None)
                continue
            # keep 4-byte alignment so the V810 can do word loads from ROM
            while pos & 3: pos += 1
            if isinstance(data, Packed):
                places.append((pos, data.size))
                pos += len(data.data)
                continue
            places.append((pos if data else 0, len(data)))
            pools[name] = pos
            pos += len(data)
        for k, (name, data) in enumerate(self.lumps):
            if isinstance(data, Ref):
                places[k] = (pools[data.pool] + data.offset, data.size)
        return places
    def write(self, path):
        body = bytearray(b'IWAD' + bytes(8))
        dirents = []
        for (name, data), (pos, size) in zip(self.lumps, self.layout()):
            nm = bytearray(name.encode('ascii')[:8].ljust(8, b'\0'))
            if isinstance(data, Packed):
                nm[0] |= 0x80
                data = data.data
            if not isinstance(data, Ref):
                while len(body) & 3: body.append(0)
                body += data
            dirents.append(be32(pos) + be32(size) + bytes(nm))
        while len(body) & 3: body.append(0)
        body[4:12] = be32(len(self.lumps)) + be32(len(body))
        out = bytes(body) + b''.join(dirents)
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        open(path, 'wb').write(out)
        return len(out)

def vb_shades(rows, gamma=0.75, normalize=False):
    """colours -> the VB's four shades, pre-dithered (2x2 ordered).
    rows[y][x]: (r, g, b) or None (transparent, kept); a colour's shade is
    its luminance ** gamma, stretched to full contrast with normalize"""
    bayer = (0, 2, 3, 1)
    lv = {c: int(round((((0.299*c[0] + 0.587*c[1] + 0.114*c[2]) / 255.0) ** gamma) * 12))
          for r in rows for c in r if c is not None}
    if normalize:
        mx = max(lv.values()) if lv else 12
        if mx > 0:
            lv = {c: min(12, max(4 if v else 0, int(round(v * 12.0 / mx)))) for c, v in lv.items()}
    return [[None if c is None else min(3, (lv[c] + bayer[(x & 1) | ((y & 1) << 1)]) >> 2)
             for x, c in enumerate(r)] for y, r in enumerate(rows)]

def vbobj(w_, h_, rows):
    """VB native picture: jagobj header with depth 2, then per column
    ceil(h/16) pairs of little-endian 32-bit (pixels, mask), 2bpp, top pixel
    in the low bits. rows[y][x]: shade 0..3 or None (transparent)"""
    nw = (h_ + 15) // 16
    hdr = be16(w_) + be16(h_) + be16(2) + be16(nw) + be16(0) + be16(0)*3
    out = bytearray()
    for x in range(w_):
        for k in range(nw):
            v = m = 0
            for j in range(min(16, h_ - k*16)):
                p = rows[k*16 + j][x]
                if p is None: continue
                v |= p << (2*j); m |= 3 << (2*j)
            out += struct.pack('<II', v, m)
    return hdr + bytes(out)

def vbpic(w_, h_, rows, rows_r=None):
    """VB native picture without a mask (the title): jagobj header with
    depth 4, then per column ceil(h/16) little-endian 32-bit words, 2bpp,
    top pixel in the low bits; rows[y][x] = shade 0..3. With rows_r, the
    right eye's picture follows the left eye's (flags 16)"""
    nw = (h_ + 15) // 16
    out = bytearray()
    for eye in (rows, rows_r) if rows_r else (rows,):
        for x in range(w_):
            for k in range(nw):
                v = 0
                for j in range(min(16, h_ - k*16)):
                    v |= eye[k*16 + j][x] << (2*j)
                out += struct.pack('<I', v)
    return be16(w_) + be16(h_) + be16(4) + be16(nw) + be16(16 if rows_r else 0) + be16(0)*3 + bytes(out)

SFX_US = 240            # the VB timer period, 12 x 20us (vb/vbport.h's VB_SFX_US)
SFX_RATE = 4167         # 1e6 / SFX_US, rounded: the rate of the WAVE files
SFX_TREBLE_HZ = 1200    # treble boost above this, before the 4-bit levels...
SFX_TREBLE_DB = 4       # ...by this much: it makes up for the low rate

def resample(smp, rate, out_rate, zeros=10, beta=5.0):
    """samples at rate -> out_rate: windowed sinc (Kaiser), cut off at the
    lower rate's Nyquist frequency, zeros crossings each side"""
    import math
    def i0(x):
        s, t, k = 1.0, 1.0, 1
        while t > 1e-12 * s:
            t *= (x / (2 * k)) ** 2; s += t; k += 1
        return s
    fc = 0.5 * min(1.0, out_rate / rate)        # cycles per input sample
    half = zeros / (2 * fc)                     # filter half-width in input samples
    n, step, ib = len(smp), rate / out_rate, i0(beta)
    out, t = [], 0.0
    while t < n - 1:
        a, b = max(0, int(math.ceil(t - half))), min(n - 1, int(t + half))
        acc = 0.0
        for k in range(a, b + 1):
            d = k - t
            r = d / half
            w = i0(beta * math.sqrt(max(0.0, 1 - r * r))) / ib
            x = 2 * fc * d
            acc += smp[k] * 2 * fc * (math.sin(math.pi * x) / (math.pi * x) if x else 1.0) * w
        out.append(acc)
        t += step
    return out

def treble_boost(x, rate, hz=SFX_TREBLE_HZ, db=SFX_TREBLE_DB):
    """first-order high shelf: x plus its high-passed part, raised by db"""
    import math
    a = math.exp(-2 * math.pi * hz / rate)
    g, hp, prev, out = 10 ** (db / 20) - 1, 0.0, x[0] if x else 0.0, []
    for v in x:
        hp = (1 + a) / 2 * (v - prev) + a * hp
        prev = v
        out.append(v + g * hp)
    return out

def vb_sfx_levels(smp, rate, treble_db=SFX_TREBLE_DB):
    """PCM on the unsigned 8-bit scale (floats) -> 4-bit levels (0..15,
    8 = silence) at the VB driver's rate (1e6 / SFX_US), an even number of
    them: resampled with a low-pass filter, the treble raised by treble_db
    above SFX_TREBLE_HZ"""
    vals = resample([v - 128 for v in smp], rate, 1e6 / SFX_US)
    vals = treble_boost(vals, 1e6 / SFX_US, db=treble_db)
    # 4 bits leave little room, and the VSU is quiet: scale each sound so
    # its 97th percentile reaches full scale through a soft knee (tanh), so
    # the louder 3% are squashed rather than hard clipped (+1.5..4.5 dB RMS
    # over plain 99.5th percentile scaling)
    import math
    mags = sorted(abs(v) for v in vals)
    ref = mags[min(len(mags) - 1, int(len(mags) * 0.97))] if mags else 1
    gain = 1.0 / max(ref, 8)
    knee = math.tanh(1.2)
    out = []
    for v in vals:
        y = math.tanh(v * gain * 1.2) / knee
        lvl = int(y * 7.5 + 8 + 0.5)
        out.append(min(15, max(0, lvl)))
    # exact silence at either end is not stored
    a, b = 0, len(out)
    while a < b and out[a] == 8: a += 1
    while b > a and out[b-1] == 8: b -= 1
    out = out[a:b]
    if len(out) & 1:
        out.append(8)
    return out

def vb_sfx(levels):
    """4-bit levels, two per byte, the first in the low nibble"""
    if len(levels) & 1:
        levels = list(levels) + [8]
    return bytes(levels[k] | (levels[k + 1] << 4) for k in range(0, len(levels), 2))
