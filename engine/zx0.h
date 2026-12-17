/* zx0.h - ZX0 unpacking, a command at a time
 *
 * ZX0 version 2, as tools/vbwad.py packs lumps and music (with salvador):
 * literals, matches with a new offset and repeats of the last offset. The
 * counts are interlaced Elias gamma codes, read a bit at a time from bytes
 * of their own between the literal and offset bytes. w_wad.c's decode()
 * unpacks lumps with it, vbsound.c music as it plays.
 */
#ifndef ZX0_H
#define ZX0_H

typedef struct
{
	const unsigned char *in;	/* the next packed byte */
	unsigned bits;		/* the bit byte's bits still to read, from bit 31, a 1 below them */
	unsigned offset;	/* the last match's offset */
	unsigned state;		/* ZX0_LITERALS: the command is literals, else a match */
} zx0_t;

#define ZX0_LITERALS 1
#define ZX0_INIT(in) { (in), 1u << 31, 1, 0 }

static inline unsigned zx0_bit(zx0_t *z)
{
	unsigned b;
	if (z->bits == 1u << 31)
		z->bits = (unsigned)*z->in++ << 24 | 1 << 23;
	b = z->bits >> 31;
	z->bits <<= 1;
	return b;
}

/* an Elias gamma code whose leading bits make v; inv: its bits inverted */
static inline unsigned zx0_elias(zx0_t *z, unsigned v, unsigned inv)
{
	while (!zx0_bit(z))
		v = v << 1 | (zx0_bit(z) ^ inv);
	return v;
}

/* the next command's length: literals (z->state ZX0_LITERALS, from z->in)
   or a match (z->offset bytes back); 0 at the end */
static inline unsigned zx0_next(zx0_t *z)
{
	unsigned hi, lo;
	if (z->state != ZX0_LITERALS && (!z->state || !zx0_bit(z))) {
		z->state = ZX0_LITERALS;
		return zx0_elias(z, 1, 0);
	}
	if (z->state == ZX0_LITERALS && !zx0_bit(z)) {
		z->state = 2;		/* a repeat of the last offset */
		return zx0_elias(z, 1, 0);
	}
	z->state = 2;
	hi = zx0_elias(z, 1, 1);
	if (hi == 256)
		return 0;
	lo = *z->in++;
	z->offset = ((hi - 1) << 7 | (127 - (lo >> 1))) + 1;
	/* the length's first bit is lo's low bit */
	return (lo & 1 ? 1 : zx0_elias(z, 2 | zx0_bit(z), 0)) + 1;
}

#endif
