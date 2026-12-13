"""Minimal PNG reader and writer (standard library only) for the data
pictures. Reads 8-bit grey, RGB and their alpha variants, and palette images
of 1 to 8 bits (with tRNS transparency), no interlace; writes 8-bit palette
images. A grAb chunk (as Doom tools such as SLADE use it) holds a sprite's
offsets."""
import struct, zlib

def write_png(path, w, h, rows, pal, clear=None, grab=None):
    """rows[y][x]: palette index; pal: (r, g, b) per index; clear: the
    transparent index, if any; grab: (x, y) offsets for a grAb chunk"""
    def chunk(typ, body):
        return struct.pack('>I', len(body)) + typ + body + struct.pack('>I', zlib.crc32(typ + body))
    raw = b''.join(b'\0' + bytes(r) for r in rows)
    png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 3, 0, 0, 0))
           + chunk(b'PLTE', bytes(c for rgb in pal for c in rgb))
           + (chunk(b'tRNS', b'\xff' * clear + b'\0') if clear is not None else b'')
           + (chunk(b'grAb', struct.pack('>ii', *grab)) if grab is not None else b'')
           + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))
    open(path, 'wb').write(png)

def read_grab(path):
    """a PNG's grAb offsets (x, y), or None"""
    d = open(path, 'rb').read()
    pos = 8
    while pos + 8 <= len(d):
        n, typ = struct.unpack('>I4s', d[pos:pos + 8])
        if typ == b'grAb':
            return struct.unpack('>ii', d[pos + 8:pos + 16])
        if typ == b'IDAT':
            return None
        pos += 12 + n
    return None

def read_png(path, alpha=False):
    """returns (width, height, rows) with rows[y][x] = (r, g, b); with
    alpha, None where a pixel is more than half transparent"""
    d = open(path, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('%s: not a PNG file' % path)
    pos = 8; idat = []; plte = None; hdr = None; trns = b''
    while pos + 8 <= len(d):
        n, typ = struct.unpack('>I4s', d[pos:pos + 8])
        body = d[pos + 8:pos + 8 + n]; pos += 12 + n
        if typ == b'IHDR': hdr = struct.unpack('>IIBBBBB', body)
        elif typ == b'PLTE': plte = body
        elif typ == b'tRNS': trns = body
        elif typ == b'IDAT': idat.append(body)
        elif typ == b'IEND': break
    if hdr is None:
        raise ValueError('%s: no PNG header' % path)
    w, h, bits, ctype, _, _, lace = hdr
    chans = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(ctype)
    if lace or chans is None or (bits != 8 and ctype != 3) or bits > 8 or (ctype == 3 and plte is None):
        raise ValueError('%s: PNG type not supported (use 8-bit RGB, grey or palette, not interlaced)' % path)
    bpp = max(1, chans * bits // 8)            # bytes per pixel for the filters
    stride = (w * chans * bits + 7) // 8
    raw = zlib.decompress(b''.join(idat))
    if len(raw) < h * (stride + 1):
        raise ValueError('%s: PNG data too short' % path)
    rows = []; prev = bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        cur = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = cur[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1: cur[i] = (cur[i] + a) & 255
            elif f == 2: cur[i] = (cur[i] + b) & 255
            elif f == 3: cur[i] = (cur[i] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                cur[i] = (cur[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
            elif f != 0:
                raise ValueError('%s: bad PNG filter' % path)
        prev = cur
        if ctype == 3:
            row = []
            for x in range(w):
                i = (cur[x * bits // 8] >> (8 - bits - x * bits % 8)) & ((1 << bits) - 1)
                if alpha and i < len(trns) and trns[i] < 128:
                    row.append(None)
                else:
                    row.append(tuple(plte[i * 3:i * 3 + 3]) if i * 3 + 3 <= len(plte) else (0, 0, 0))
        elif chans < 3:
            row = [None if alpha and chans == 2 and cur[x * 2 + 1] < 128 else (cur[x * chans],) * 3 for x in range(w)]
        else:
            row = [None if alpha and chans == 4 and cur[x * 4 + 3] < 128 else tuple(cur[x * chans:x * chans + 3]) for x in range(w)]
        rows.append(row)
    return w, h, rows
