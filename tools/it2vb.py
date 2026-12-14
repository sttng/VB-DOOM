"""Impulse Tracker modules -> Virtual Boy VSU music lumps.

The VSU has five wavetable channels (32-sample waves, 4 slots of which are
free for music) and one noise channel. Songs are played back by IT rules here,
on the host, one tick at a time; the result is reduced to NVOICE wave voices
plus a noise voice for drums and written out as a per-tick stream of register
changes, so the player on the VB only copies bytes into the VSU.

Stream (one per order position, identical ones shared):
  0x00-0x3F          wait n+1 ticks
  0x40+v  lrv        pan/level of voice v (LRV value before the music volume)
  0x80|v<<4|f ...    voice v (0..NVOICE-1 waves, NVOICE = noise) update,
                     f bit0: freq (2 bytes, 11-bit register value)
                       bit1: EV0 (1 byte)
                       bit2: wave slot (waves) / EV1 (noise: tap<<4|1)
                       bit3: key on (restart the channel)
  0xFE lo hi         tick length in microseconds
  0xFF               end of this order position

Lump: 'VBMZ' u8 nstreams u8 norders u8 loop_order u8 0,
      u16 offset[nstreams] (from lump start), u8 order[norders], streams,
      each LZSS-packed on its own (vbwad.lzss_pack, no end marker: 0xFF
      ends it) with matches reaching back at most MUS_WINDOW bytes, so the
      player unpacks it as it plays through a ring of that size.
Waves: one lump 'MUSWAVES' of 4 x 32 levels (0..63), shared by all songs.
"""
import struct, math, collections
from vbwad import lzss_pack

MUS_WINDOW = 512     # vb/vbsound.c's MUS_RING

NVOICE = 3          # wave voices for music (VSU channels 1-3)
NOISE = NVOICE      # voice index of the noise channel

# ------------------------------------------------------------------ IT file

def load_it(path):
    d = open(path, 'rb').read()
    ordnum, insnum, smpnum, patnum, cwt, cmwt, flags, special = struct.unpack('<8H', d[0x20:0x30])
    m = dict(name=d[4:30].rstrip(b'\0').decode('latin1'), flags=flags,
             gv=d[0x30], mv=d[0x31], speed=d[0x32], tempo=d[0x33],
             chpan=list(d[0x40:0x80]), chvol=list(d[0x80:0xC0]))
    p = 0xC0
    m['orders'] = list(d[p:p + ordnum]); p += ordnum
    insoff = struct.unpack('<%dI' % insnum, d[p:p + 4 * insnum]); p += 4 * insnum
    smpoff = struct.unpack('<%dI' % smpnum, d[p:p + 4 * smpnum]); p += 4 * smpnum
    patoff = struct.unpack('<%dI' % patnum, d[p:p + 4 * patnum]); p += 4 * patnum
    m['smps'] = []
    for o in smpoff:
        s = d[o:o + 0x50]
        sm = dict(name=s[0x14:0x2E].rstrip(b'\0').decode('latin1'), gvl=s[0x11], flags=s[0x12],
                  vol=s[0x13], dfp=s[0x2F])
        sm['len'], sm['lbeg'], sm['lend'], sm['c5'], _, _, ptr = struct.unpack('<7I', s[0x30:0x4C])
        n = sm['len']
        if not (sm['flags'] & 1) or (sm['flags'] & 8):
            sm['data'] = []
        elif sm['flags'] & 2:
            sm['data'] = [v / 32768 for v in struct.unpack('<%dh' % n, d[ptr:ptr + 2 * n])]
        else:
            sm['data'] = [(v if v < 128 else v - 256) / 128 for v in d[ptr:ptr + n]]
        m['smps'].append(sm)
    m['ins'] = []
    for o in insoff:
        s = d[o:o + 0x230]
        ins = dict(name=s[0x20:0x3A].rstrip(b'\0').decode('latin1'),
                   fade=struct.unpack('<H', s[0x14:0x16])[0], gbv=s[0x18], dfp=s[0x19],
                   kb=[(s[0x40 + 2 * i], s[0x41 + 2 * i]) for i in range(120)])
        e = s[0x130:]
        ins['env'] = dict(flags=e[0], n=e[1], lpb=e[2], lpe=e[3], slb=e[4], sle=e[5],
                          pts=[(e[6 + 3 * i], struct.unpack('<H', e[7 + 3 * i:9 + 3 * i])[0]) for i in range(e[1])])
        m['ins'].append(ins)
    m['pats'] = []
    for o in patoff:
        if o == 0:
            m['pats'].append([{} for _ in range(64)]); continue
        plen, rows = struct.unpack('<HH', d[o:o + 4])
        q = o + 8
        lastmask = [0] * 64; last = [dict() for _ in range(64)]
        grid = []
        for r in range(rows):
            row = {}
            while True:
                cv = d[q]; q += 1
                if cv == 0: break
                ch = (cv - 1) & 63
                if cv & 128: lastmask[ch] = d[q]; q += 1
                mk = lastmask[ch]; e = {}
                if mk & 1: last[ch]['note'] = d[q]; q += 1
                if mk & 2: last[ch]['ins'] = d[q]; q += 1
                if mk & 4: last[ch]['vol'] = d[q]; q += 1
                if mk & 8: last[ch]['cmd'] = (d[q], d[q + 1]); q += 2
                for bit, k in ((1, 'note'), (2, 'ins'), (4, 'vol'), (8, 'cmd')):
                    if mk & bit or mk & (bit << 4): e[k] = last[ch][k]
                row[ch] = e
            grid.append(row)
        m['pats'].append(grid)
    return m

# ------------------------------------------------------------- classification

DRUMS = [('kick', ('bass drum', 'kick')), ('snare', ('snare', 'clap', 'rim')),
         ('hatc', ('closed hi', 'pedal hi')), ('hato', ('open hi', 'hi-hat', 'hihat')),
         ('cym', ('cymbal', 'crash', 'ride', 'splash', 'chinese', 'reverse cym')),
         ('tom', ('tom', 'conga', 'bongo', 'timbale', 'synth drum', 'timpani')),
         ('click', ('claves', 'wood', 'triangle', 'cowbell', 'tambourine', 'fretnoise'))]

def drum_kind(name):
    n = name.lower()
    for kind, keys in DRUMS:
        if any(k in n for k in keys):
            return kind
    return None


# ------------------------------------------------------------------- player

class Chan:
    def __init__(s):
        s.note = None; s.ins = 0; s.smp = None; s.vol = 0; s.pitch = 0.0; s.on = False
        s.chvol = 64; s.pan = 32; s.env_t = 0; s.released = False; s.fade = 1024
        s.keyon = False; s.porta_mem = 0; s.cut_at = -1; s.delay = -1; s.pending = None
        s.drum = None; s.age = 0

def render(m):
    """IT playback; yields (tick_us, order_index, [chan snapshots]) per tick"""
    lin = bool(m['flags'] & 8); insmode = bool(m['flags'] & 4)
    speed, tempo, gvol = m['speed'], m['tempo'], m['gv']
    chans = [Chan() for _ in range(64)]
    for i, c in enumerate(chans):
        c.chvol = m['chvol'][i]; c.pan = m['chpan'][i] & 127
    orders = m['orders']
    oi, row = 0, 0
    visited = set()
    loop_order = 0
    out = []
    while True:
        while oi < len(orders) and orders[oi] == 254: oi += 1
        if oi >= len(orders) or orders[oi] == 255:
            loop_order = 0
            break
        if (oi, row) in visited:
            loop_order = oi
            break
        visited.add((oi, row))
        pat = m['pats'][orders[oi]]
        rowdata = pat[row] if row < len(pat) else {}
        nexto, nextr = oi, row + 1
        jump = brk = None
        # row start: read events
        for ch, e in rowdata.items():
            c = chans[ch]
            cmd, par = e.get('cmd', (0, 0))
            c.cut_at = -1; c.delay = -1
            c.pending = e
            if cmd == 19 and (par >> 4) == 0xD and (par & 15):       # SDx note delay
                c.delay = par & 15
            if cmd == 19 and (par >> 4) == 0xC:                      # SCx note cut
                c.cut_at = par & 15
            if cmd == 1 and par: speed = par                          # Axx
            if cmd == 20 and par >= 0x20: tempo = par                 # Txx
            if cmd == 2: jump = par                                   # Bxx
            if cmd == 3: brk = (par >> 4) * 10 + (par & 15)           # Cxx
            if cmd == 22: gvol = min(128, par)                        # Vxx
            if cmd == 24: c.pan = par // 4                            # Xxx (0..255 -> 0..64)
        for t in range(speed):
            for ch, c in enumerate(chans):
                e = c.pending
                if e is not None and t == max(0, c.delay):
                    trigger(m, c, e, insmode)
                    c.pending = None
                # E/F portamento (linear slides: xx/16 semitone a tick, fine
                # EFx x/16 and extra fine EEx x/64 once on tick 0)
                ev = rowdata.get(ch)
                if ev and t > 0 and 'cmd' in ev:
                    cmd, par = ev['cmd']
                    if cmd in (5, 6):
                        if par: c.porta_mem = par
                        p = c.porta_mem
                        if p < 0xE0:
                            d = p * 4 / 64
                            c.pitch += -d if cmd == 5 else d
                if c.cut_at == t:
                    c.vol = 0
                if ev and t == 0 and 'cmd' in ev:
                    cmd, par = ev['cmd']
                    if cmd in (5, 6):
                        if par: c.porta_mem = par
                        p = c.porta_mem
                        if p >= 0xF0:
                            d = (p & 15) * 4 / 64
                            c.pitch += -d if cmd == 5 else d
                        elif p >= 0xE0:
                            d = (p & 15) / 64
                            c.pitch += -d if cmd == 5 else d
                advance_env(m, c, insmode)
            snap = []
            for ch, c in enumerate(chans):
                if c.on and c.note is not None:
                    v = final_vol(m, c, gvol, insmode)
                    snap.append(dict(ch=ch, pitch=c.pitch, vol=v, ins=c.ins, smp=c.smp, drum=c.drum,
                                     keyon=c.keyon, pan=c.pan))
                c.keyon = False
            out.append((int(2500000 / tempo), oi, snap))
        if jump is not None:
            nexto, nextr = jump, 0
        if brk is not None:
            if jump is None: nexto = oi + 1
            nextr = brk
        if nextr >= len(pat) and jump is None and brk is None:
            nexto, nextr = oi + 1, 0
        oi, row = nexto, nextr
    return out, loop_order

def trigger(m, c, e, insmode):
    note = e.get('note'); ins = e.get('ins')
    if ins:
        c.ins = ins
    if note is not None and note >= 254:          # cut / off
        if note == 254: c.vol = 0; c.on = False
        else: c.released = True
        return
    if note is not None and note == 246:          # fade
        c.released = True
        return
    if note is not None and note < 120:
        smpn, rn = None, note
        if insmode:
            if not (1 <= c.ins <= len(m['ins'])): return
            I = m['ins'][c.ins - 1]
            rn, smpn = I['kb'][note]
            name = I['name']
        else:
            smpn = c.ins
            name = m['smps'][smpn - 1]['name'] if 1 <= smpn <= len(m['smps']) else ''
        if not smpn or smpn > len(m['smps']):
            return
        sm = m['smps'][smpn - 1]
        c.smp = smpn
        c.note = note
        # pitch: MIDI note of the sound (c5 speed shifts it)
        # the GS samples are tuned so that note N sounds at MIDI pitch N
        c.pitch = float(rn)
        c.on = True; c.keyon = True; c.env_t = 0; c.released = False; c.fade = 1024
        c.drum = drum_kind(name)
        c.vol = sm['vol']
        c.age = 0
    elif ins and c.smp:
        c.vol = m['smps'][c.smp - 1]['vol']
    v = e.get('vol')
    if v is not None and v <= 64:
        c.vol = v

def env_value(env, t, released):
    pts = env['pts']
    if not pts: return 64, t
    # sustain loop
    if (env['flags'] & 4) and not released and env['sle'] < len(pts):
        a, b = pts[env['slb']][1], pts[env['sle']][1]
        if t > b: t = a + (t - a) % max(1, b - a) if b > a else b
    elif (env['flags'] & 2) and env['lpe'] < len(pts):
        a, b = pts[env['lpb']][1], pts[env['lpe']][1]
        if t > b: t = a + (t - a) % max(1, b - a) if b > a else b
    if t >= pts[-1][1]: return pts[-1][0], t
    for i in range(len(pts) - 1):
        (y0, x0), (y1, x1) = pts[i], pts[i + 1]
        if x0 <= t <= x1:
            return y0 + (y1 - y0) * (t - x0) / max(1, x1 - x0), t
    return pts[-1][0], t

def advance_env(m, c, insmode):
    if not c.on: return
    c.age += 1
    if insmode and 1 <= c.ins <= len(m['ins']):
        I = m['ins'][c.ins - 1]
        if I['env']['flags'] & 1:
            _, c.env_t = env_value(I['env'], c.env_t + 1, c.released)
        if c.released:
            c.fade = max(0, c.fade - I['fade'])
            if c.fade == 0: c.on = False
    elif c.released:
        c.on = False

def final_vol(m, c, gvol, insmode):
    v = c.vol / 64 * c.chvol / 64 * gvol / 128
    if c.smp: v *= m['smps'][c.smp - 1]['gvl'] / 64
    if insmode and 1 <= c.ins <= len(m['ins']):
        I = m['ins'][c.ins - 1]
        v *= I['gbv'] / 128
        if I['env']['flags'] & 1:
            ev, _ = env_value(I['env'], c.env_t, c.released)
            v *= ev / 64
        v *= c.fade / 1024
    return v

# ------------------------------------------------------------- VSU mapping

def freq_reg(midi):
    hz = 440.0 * 2 ** ((midi - 69) / 12)
    while hz < 77.0: hz *= 2                # lowest the VSU plays: 76.3 Hz
    r = int(round(2048 - 156250.0 / hz))
    return max(0, min(2047, r))

DRUMSET = {   # noise clock register, tap, EV0 (level set per hit), priority
    'kick': (1790, 0, 0x00, 5), 'snare': (2010, 0, 0x01, 6), 'tom': (1900, 0, 0x01, 4),
    'hatc': (2040, 0, 0x00, 2), 'hato': (2040, 0, 0x02, 3), 'cym': (2030, 0, 0x04, 3),
    'click': (2000, 6, 0x00, 1)}

def lrv_of(pan, level=15):
    p = max(0, min(64, pan)) / 64
    l = min(1.0, 2 * (1 - p)); r = min(1.0, 2 * p)
    return (int(round(level * l)) << 4) | int(round(level * r))

def song_frames(m, wave_of_ins):
    """per tick: tick_us, order, [voice states]; voice = None or dict(freq, ev0, wave, keyon, lrv)"""
    ticks, loop_order = render(m)
    importance = collections.Counter()
    for _, _, snap in ticks:
        for s in snap:
            if not s['drum'] and s['keyon']:
                importance[s['ch']] += 1
    held = [None] * NVOICE          # IT channel per voice
    frames = []
    noise_state = None
    for tick_us, oi, snap in ticks:
        mel = {s['ch']: s for s in snap if not s['drum'] and s['vol'] > 0.02}
        # drop voices whose channel went quiet or retriggered with nothing
        for v in range(NVOICE):
            if held[v] is not None and held[v] not in mel:
                held[v] = None
        free = [v for v in range(NVOICE) if held[v] is None]
        cands = sorted((ch for ch in mel if ch not in held),
                       key=lambda ch: (-mel[ch]['keyon'], -mel[ch]['vol'] * (1 + importance[ch] / 50)))
        for ch in cands:
            if free:
                held[free.pop(0)] = ch
            else:
                # a new note may take the voice of the quietest held note
                if not mel[ch]['keyon']: continue
                v = min(range(NVOICE), key=lambda v: mel[held[v]]['vol'])
                if mel[held[v]]['vol'] < mel[ch]['vol'] * 0.8:
                    held[v] = ch
        voices = []
        for v in range(NVOICE):
            ch = held[v]
            if ch is None:
                voices.append(None); continue
            s = mel[ch]
            lvl = max(1, min(15, int(round(s['vol'] * 15 * 1.25))))
            voices.append(dict(freq=freq_reg(s['pitch']), ev0=lvl << 4, wave=wave_of_ins(s), keyon=s['keyon'],
                               lrv=lrv_of(s['pan']), ch=ch))
        # drums: the most important new hit this tick
        hits = [s for s in snap if s['drum'] and s['keyon'] and s['vol'] > 0.02]
        if hits:
            h = max(hits, key=lambda s: (DRUMSET[s['drum']][3], s['vol']))
            fr, tap, ev, pr = DRUMSET[h['drum']]
            if h['drum'] == 'tom':
                fr = max(1700, min(2030, 1700 + int((h['pitch'] - 40) * 9)))
            lvl = max(1, min(15, int(round(h['vol'] * 15 * 0.675))))   # drums: 3/4 of the earlier 0.9
            noise_state = dict(freq=fr, ev0=(lvl << 4) | ev, wave=(tap << 4) | 1, keyon=True, lrv=lrv_of(h['pan']))
        elif noise_state is not None:
            noise_state = dict(noise_state, keyon=False)
        voices.append(noise_state)
        frames.append((tick_us, oi, voices))
    return frames, loop_order

# ------------------------------------------------------------------ encoding

def encode(frames, loop_order):
    """streams per order position, deduplicated"""
    segs = collections.OrderedDict()
    cur_us = None
    shadow = [dict(freq=None, ev0=None, wave=None, lrv=None) for _ in range(NVOICE + 1)]
    by_order = collections.defaultdict(list)
    for f in frames:
        by_order[f[1]].append(f)
    order_list = []
    for oi in sorted(by_order):
        out = bytearray()
        # every stream starts from a known state: full state at its start
        state = [dict(freq=None, ev0=None, wave=None, lrv=None) for _ in range(NVOICE + 1)]
        wait = 0
        first = True
        for tick_us, _, voices in by_order[oi]:
            ev = bytearray()
            if first:
                ev += bytes([0xFE, tick_us & 255, tick_us >> 8])
            elif tick_us != cur_tick:
                ev += bytes([0xFE, tick_us & 255, tick_us >> 8])
            cur_tick = tick_us
            for v, st in enumerate(voices):
                sh = state[v]
                if v == NOISE and (st is None or not st['keyon']):
                    continue            # drums decay on their own envelope
                if st is None:
                    if sh['ev0'] not in (None, 0) or first:
                        ev += bytes([0x80 | v << 4 | 2, 0])
                        sh['ev0'] = 0
                    continue
                flags = 0; data = bytearray()
                if st['freq'] != sh['freq'] or st['keyon']:
                    flags |= 1; data += bytes([st['freq'] & 255, st['freq'] >> 8])
                if st['ev0'] != sh['ev0'] or st['keyon']:
                    flags |= 2; data += bytes([st['ev0']])
                if st['wave'] != sh['wave']:
                    flags |= 4; data += bytes([st['wave']])
                if st['keyon']:
                    flags |= 8
                if st['lrv'] != sh['lrv']:
                    ev += bytes([0x40 + v, st['lrv']])
                    sh['lrv'] = st['lrv']
                if flags:
                    ev += bytes([0x80 | v << 4 | flags]) + data
                    sh.update(freq=st['freq'], ev0=st['ev0'], wave=st['wave'])
            first = False
            if ev:
                while wait:
                    k = min(wait, 64); out.append(k - 1); wait -= k
                out += ev
            wait += 1
        while wait:
            k = min(wait, 64); out.append(k - 1); wait -= k
        out.append(0xFF)
        key = bytes(out)
        if key not in segs:
            segs[key] = len(segs)
        order_list.append(segs[key])
    # loop target: position in order_list of loop_order
    orders_sorted = sorted(by_order)
    lp = orders_sorted.index(loop_order) if loop_order in orders_sorted else 0
    hdr = bytearray(b'VBMZ') + bytes([len(segs), len(order_list), lp, 0])
    offs = []
    body = bytearray()
    base = len(hdr) + 2 * len(segs) + len(order_list)
    base += base & 1
    for k in segs:
        offs.append(base + len(body)); body += lzss_pack(k, MUS_WINDOW, end=False)
    for o in offs:
        hdr += struct.pack('<H', o) if o < 65536 else b''
    if any(o >= 65536 for o in offs):
        raise ValueError('song too large')
    hdr += bytes(order_list)
    if len(hdr) & 1: hdr += b'\0'
    return bytes(hdr + body)

# ------------------------------------------------------------- waves (global)

# Four drawn waves (32 levels, 0..63) cover the instruments; a sampled cycle
# of a General MIDI guitar or pad played back from 32 points sounds no better
# and clusters badly. 1: overdriven guitar, 2: bass (saw), 3: pads and
# strings (soft), 4: leads, keys, brass (square-ish).
WAVE_KEYS = [(2, ('bass', 'contrabass')),
             (3, ('string', 'str', 'pad', 'choir', 'glass', 'viola', 'soundtrack', 'goblin', 'halo', 'aahs',
                  'ocarina', 'piccolo')),
             (1, ('gt', 'guitar', 'distortion', 'overdrive')),
             (4, ('saw', 'brass', 'calliope', 'harpsi', 'clav', 'kalimba', 'harp', 'santur', 'music box',
                  'square', 'lead', 'organ', 'piano'))]

def drawn_waves():
    def q(f):
        v = [f(i / 32.0) for i in range(32)]
        lo, hi = min(v), max(v)
        return [int(round((x - lo) / (hi - lo) * 63)) for x in v]
    saw = lambda t: 1 - 2 * t
    guitar = q(lambda t: math.tanh(2.5 * (saw(t) + 0.6 * math.sin(4 * math.pi * t))))
    bass = q(lambda t: saw(t) + 0.3 * math.sin(2 * math.pi * t))
    pad = q(lambda t: (1 - 4 * abs(t - 0.5)) + 0.25 * math.sin(4 * math.pi * t))
    lead = q(lambda t: (1 if t < 0.375 else -1) + 0.3 * saw(t))
    return [guitar, bass, pad, lead]

def wave_for(name):
    n = name.lower()
    for w, keys in WAVE_KEYS:
        if any(k in n for k in keys):
            return w
    return 4

def make_waves(songs):
    assign = {}
    for m in songs:
        for key, sm, name in iter_melodic(m):
            assign[key] = wave_for(name) - 1
    return drawn_waves(), assign

def iter_melodic(m):
    insmode = bool(m['flags'] & 4)
    if insmode:
        for i, I in enumerate(m['ins']):
            if drum_kind(I['name']): continue
            cnt = collections.Counter(s for _, s in I['kb'] if s)
            if not cnt: continue
            smpn = cnt.most_common(1)[0][0]
            yield (m['name'], i + 1), m['smps'][smpn - 1], I['name']
    else:
        for i, sm in enumerate(m['smps']):
            if drum_kind(sm['name']): continue
            yield (m['name'], i + 1), sm, sm['name']

