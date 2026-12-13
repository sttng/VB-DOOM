"""IMA ADPCM WAVE files (format 0x11, mono), as Doom 32X Resurrection stores
its sound effects: decoded to 16-bit samples."""
import struct

STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]

def chunks(d):
    if d[:4] != b'RIFF' or d[8:12] != b'WAVE':
        raise ValueError('not a WAVE file')
    pos, out = 12, {}
    while pos + 8 <= len(d):
        cid, n = d[pos:pos + 4], struct.unpack('<I', d[pos + 4:pos + 8])[0]
        out[cid] = d[pos + 8:pos + 8 + n]
        pos += 8 + n + (n & 1)
    return out

def decode(d):
    """(sample rate, [16-bit samples])"""
    c = chunks(d)
    tag, chans, rate, _, align, bits = struct.unpack('<HHIIHH', c[b'fmt '][:16])
    if tag != 0x11 or chans != 1 or bits != 4:
        raise ValueError('not mono 4-bit IMA ADPCM (format %#x, %d channels)' % (tag, chans))
    count = struct.unpack('<I', c[b'fact'][:4])[0] if b'fact' in c else None
    data, out = c[b'data'], []
    for b in range(0, len(data) - 3, align):
        blk = data[b:b + align]
        pred, idx = struct.unpack('<hB', blk[:3])
        idx = min(88, idx)
        out.append(pred)
        for byte in blk[4:]:
            for nib in (byte & 15, byte >> 4):     # low nibble first
                step = STEPS[idx]
                diff = step >> 3
                if nib & 1: diff += step >> 2
                if nib & 2: diff += step >> 1
                if nib & 4: diff += step
                pred = max(-32768, min(32767, pred - diff if nib & 8 else pred + diff))
                idx = max(0, min(88, idx + INDEX[nib & 7]))
                out.append(pred)
    return rate, out[:count] if count is not None else out
