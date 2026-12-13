"""Reader for the big-endian Jaguar/32X IWAD (with LZSS-compressed lumps)
and its pictures."""
import struct

def lzss_decode(inp, outlen=None):
    out = bytearray(); i = 0; idbyte = 0; get = 0
    while True:
        if get == 0:
            idbyte = inp[i]; i += 1
        if idbyte & 1:
            pos = (inp[i] << 4) | (inp[i+1] >> 4)
            ln = (inp[i+1] & 0xf) + 1
            i += 2
            if ln == 1: break
            src = len(out) - pos - 1
            for j in range(ln): out.append(out[src+j])
        else:
            out.append(inp[i]); i += 1
        idbyte >>= 1; get = (get + 1) & 7
        if outlen is not None and len(out) >= outlen: break
    return bytes(out)

def jag_pic(d):
    """a Jaguar/32X picture (jagobj): (w, h, rows) with rows[y][x] a palette
    index, or None where colour 0 is (the background around digits and faces).
    Depth 3: 8 bits a pixel; depth 2: 4 bits, index = base + 2 * nibble"""
    w, h, depth, index, flags = struct.unpack('>5h', d[:10])
    if depth == 2:
        base = (index << 1 if flags & 4 else index) + (1 if flags & 2 else 0)
        row = (w + 1) // 2
        px = [[base + 2 * ((d[16 + y * row + x // 2] >> (0 if x & 1 else 4)) & 15) for x in range(w)] for y in range(h)]
        return w, h, px
    if depth != 3:
        raise ValueError('picture depth %d not supported' % depth)
    if flags & 1:     # column major
        px = [[d[16 + x * h + y] for x in range(w)] for y in range(h)]
    else:
        px = [[d[16 + y * w + x] for x in range(w)] for y in range(h)]
    return w, h, [[(c or None) for c in r] for r in px]

class JagWad:
    def __init__(self, path):
        d = open(path, 'rb').read(); self.d = d
        n, ofs = struct.unpack('>ii', d[4:12])
        self.lumps = []
        for k in range(n):
            p, s, nm = struct.unpack('>ii8s', d[ofs+16*k:ofs+16*k+16])
            comp = bool(nm[0] & 0x80)
            nm = bytes([nm[0] & 0x7f]) + nm[1:]
            self.lumps.append((nm.split(b'\0')[0].decode('latin1').upper(), p, s, comp))
    def num(self, name, start=0):
        for k in range(start, len(self.lumps)):
            if self.lumps[k][0] == name.upper(): return k
        return -1
    def data(self, k):
        nm, p, s, comp = self.lumps[k]
        if not comp: return self.d[p:p+s]
        return lzss_decode(self.d[p:], s)[:s]
