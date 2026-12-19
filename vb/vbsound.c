/* vbsound.c - sound effects and music on the VSU
 *
 * The VSU can't play samples: the timer interrupt (vb_timer_isr, 4.2 kHz
 * while a sound plays) writes each 4-bit sample into the volume registers
 * of channels playing a constant wave. The sounds playing share channels
 * 1-5, each writing the same value to all of its channels, which add up:
 * mixing is free and each sound keeps its stereo position. A new sound
 * takes channels from the one holding the most; a finished sound's go to
 * the others at the next S_UpdateSounds().
 *
 * Music (D_* lumps, tools/it2vb.py) takes channels 1-3 and the noise
 * channel; effects then share 4-5. A song is a stream of register writes
 * per tracker tick, replayed by the same interrupt; ZX0-packed (two streams
 * where it loops to a later position), unpacked a byte at a time through a
 * ring of MUS_RING bytes.
 *
 * Sound lumps (DS*): two samples per byte, the first in the low nibble,
 * levels 0-15, 8 silence. Silence is 8 on both sides at any volume, so
 * sounds start and stop without a click.
 */
#include "doomdef.h"
#include "p_local.h"


#include "vbport.h"
#include "zx0.h"

#define VSU_CH(n, o)   VSU_REG(0x400 + (n) * 0x40 + (o))
#define VSU_INT  0x00
#define VSU_LRV  0x04
#define VSU_FQL  0x08
#define VSU_FQH  0x0C
#define VSU_EV0  0x10
#define VSU_EV1  0x14
#define VSU_RAM  0x18

#ifdef VBHOST
uint8_t vb_vsu_sim[0x600];
#define VB_DI()
#define VB_EI()
#else
#define VB_DI() __asm__ volatile ("sei" ::: "memory")
#define VB_EI() __asm__ volatile ("cli" ::: "memory")
#endif

#define NCH      5       /* wave channels 1-5; 6 is noise only */
#define IDLE_LRV 0x88
#define MUS_NV   3       /* music wave voices: channels 1-3 */
#define NOISE_CH 5

#define S_CLIPPING_DIST (1224 * FRACUNIT)
#define S_CLOSE_DIST    (200 * FRACUNIT)
#define S_ATTENUATOR    ((S_CLIPPING_DIST - S_CLOSE_DIST) >> FRACBITS)
#define S_STEREO_SWING  (96 * FRACUNIT)

typedef struct {
	const uint8_t *volatile data;   /* NULL: idle (the samples play from vb_isnd) */
	volatile int nch;               /* channels it drives */
	volatile uint8_t *lrv[NCH];     /* their LRV registers */
	mobj_t *mobj;
	int sfx, vol;
	unsigned started;
} vbsnd_t;

static vbsnd_t snd[NCH];            /* at most one sound per channel */
static const uint8_t *sfxdata[NUMSFX];
static int sfxlen[NUMSFX];
static unsigned startcount;
static int sound_ok;
static int sfx_first;               /* the effects' first channel (MUS_NV while music has 1-3) */

/* the timer interrupt's variables (vbport.h); VBI_*: their addresses' low
   halves, for a register holding hi(_vb_irq) (vb.ld keeps .data where that
   is the same for all of it) */
#define MUS_NEVER 0x7fffffff
volatile vb_irq_t vb_irq = { .mus_due = MUS_NEVER, .mus_tick_us = 31250, .us_left = 1000, .us_inc = VB_SFX_US };
#define VBI_FIRST   "lo(_vb_irq)"
#define VBI_MUSDUE  "lo(_vb_irq+4)"
#define VBI_MS      "lo(_vb_irq+12)"
#define VBI_USLEFT  "lo(_vb_irq+16)"
#define VBI_USINC   "lo(_vb_irq+18)"
_Static_assert(__builtin_offsetof(vb_irq_t, first) == 0 && __builtin_offsetof(vb_irq_t, mus_due) == 4 &&
	__builtin_offsetof(vb_irq_t, ms) == 12 && __builtin_offsetof(vb_irq_t, us_left) == 16 &&
	__builtin_offsetof(vb_irq_t, us_inc) == 18, "VBI_*");

/* music */
static const uint8_t *mus_lump;     /* playing song, NULL: none */
#define MUS_RING 1024               /* tools/it2vb.py's MUS_WINDOW */
static uint8_t mus_ring[MUS_RING];  /* the stream's last bytes, for its matches */
static zx0_t mus_z;                 /* the stream's unpacking (zx0.h) */
static unsigned mus_out;            /* bytes unpacked from this stream */
static unsigned mus_left, mus_src;  /* bytes left in the ZX0 command; a match's ring position */
#define mus_on vb_irq.mus_on
static const uint8_t *mus_loop;     /* the stream it repeats */
static int mus_looping, mus_wait;
#define mus_due vb_irq.mus_due
#define mus_tick_us vb_irq.mus_tick_us
static uint8_t mus_lrv[MUS_NV + 1];
static uint8_t mus_vtab[16];
static int mus_vol = -1;
static void mus_tick(void) __attribute__((used, noinline));
static void mus_step(void);

extern VINT sfxvolume;

/* ---- interrupt side ---- */

/* The timer interrupt's view of a sound slot; the playing ones are linked
   from vb_irq.first, in slot order. Changed only with interrupts off. */
typedef struct isnd_s {
	uint32_t cur;           /* 0: the next sample: twice its byte's address, + 1 for the high nibble */
	uint32_t end;           /* 4: cur past the last sample */
	struct isnd_s *next;    /* 8: the next sound playing, NULL: none */
	uint8_t mask;           /* 12: channels it drives, ISND_CH(j) for channel j */
	uint8_t pad[3];
	uint8_t tab[16];        /* 16: sample level -> LRV register value */
} isnd_t;
isnd_t vb_isnd[NCH];
/* the interrupt shifts the mask out from channel 5 down and stops when
   nothing is left: with music playing, the effects have channels 4-5 */
#define ISND_CH(j) (0x10 >> (j))
_Static_assert(__builtin_offsetof(isnd_t, end) == 4 && __builtin_offsetof(isnd_t, next) == 8 &&
	__builtin_offsetof(isnd_t, mask) == 12 && __builtin_offsetof(isnd_t, tab) == 16 && NCH == 5, "isnd_t");

/* with no sound playing the timer runs 6x slower (still keeping vb_ms) */
static int nactive;                     /* sounds playing */
static uint8_t tlr_fast = VB_SFX_US / 20 - 1, tlr_slow = VB_SFX_US / 20 * 6 - 1;

#ifdef VBHOST
#define SET_RATE(fast)
#else
#define SET_RATE(fast) do { \
	HW_TLR = (fast) ? tlr_fast : tlr_slow; \
	vb_irq.us_inc = (fast) ? VB_SFX_US : VB_SFX_US * 6; \
} while (0)
#endif

static void isnd_sync(void)
{
	isnd_t *next = NULL;
	int i;
	for (i = NCH - 1; i >= 0; i--)
		if (snd[i].data) {
			vb_isnd[i].next = next;
			next = &vb_isnd[i];
		}
	vb_irq.first = next;
}

/* from the timer interrupt: e has played out */
void vb_snd_end(isnd_t *e) __attribute__((used));
void vb_snd_end(isnd_t *e)
{
	vbsnd_t *c = &snd[e - vb_isnd];
	int j;
	for (j = 0; j < NCH; j++)
		if (e->mask & ISND_CH(j))
			VSU_REG(0x404 + j * 0x40) = IDLE_LRV;
	e->mask = 0;
	c->data = NULL;
	c->nch = 0;             /* its channels are free again */
	if (--nactive == 0)
		SET_RATE(0);
	isnd_sync();
}

#ifndef VBHOST
/* The timer interrupt. The game pushes it out of the instruction cache, so
   the usual path is short and in one piece: each 16 bytes of it cost 26
   cycles to fetch, and as much again where the game has to fetch its own
   code back. Music ticks, the millisecond count and calls into C branch off
   it. The vector pushed r1; r10-r12 are saved here, ISR_CALLC saves what
   else C may change. Each playing sound writes its next sample's LRV value
   to its channels. Loads come before the stores they would have to wait
   for. */
#define ISR_CALLC(fn, arg) \
	"	addi	-52, sp, sp\n" \
	"	st.w	r6, 0[sp]\n	st.w	r7, 4[sp]\n	st.w	r8, 8[sp]\n	st.w	r9, 12[sp]\n" \
	"	st.w	r13, 16[sp]\n	st.w	r14, 20[sp]\n	st.w	r15, 24[sp]\n	st.w	r16, 28[sp]\n" \
	"	st.w	r17, 32[sp]\n	st.w	r18, 36[sp]\n	st.w	r19, 40[sp]\n	st.w	r30, 44[sp]\n" \
	"	st.w	lp, 48[sp]\n" \
	arg \
	"	jal	" fn "\n" \
	"	ld.w	0[sp], r6\n	ld.w	4[sp], r7\n	ld.w	8[sp], r8\n	ld.w	12[sp], r9\n" \
	"	ld.w	16[sp], r13\n	ld.w	20[sp], r14\n	ld.w	24[sp], r15\n	ld.w	28[sp], r16\n" \
	"	ld.w	32[sp], r17\n	ld.w	36[sp], r18\n	ld.w	40[sp], r19\n	ld.w	44[sp], r30\n" \
	"	ld.w	48[sp], lp\n" \
	"	addi	52, sp, sp\n"
__asm__(
	"	.section .text.vb_timer_irq, \"ax\"\n"
	"	.align	1\n"
	"	.global	_vb_timer_isr\n"
	"_vb_timer_isr:\n"
	"	addi	-12, sp, sp\n"
	"	st.w	r10, 0[sp]\n"
	"	movhi	0x0200, r0, r10\n"
	"	st.w	r11, 4[sp]\n"
	/* clear the zero flag: as in vb_hal_init */
	"	movea	0x11, r0, r11\n"            /* T_ENB | T_CLKSEL */
	"	st.b	r11, 0x20[r10]\n"
	"	add	8, r11\n"                   /* T_ENB | T_INTENB | T_CLKSEL */
	"	st.w	r12, 8[sp]\n"
	"	st.b	r11, 0x20[r10]\n"
	"	movhi	hi(_vb_irq), r0, r1\n"
	"	ld.w	" VBI_FIRST "[r1], r10\n"   /* the first sound playing */
	"	cmp	0, r10\n"
	"	be	.Ltime\n"
	/* sound effects: r10 a sound */
	".Lfx:\n"
	"	ld.w	0[r10], r11\n"              /* its next sample */
	"	ld.w	4[r10], r12\n"
	"	cmp	r12, r11\n"
	"	mov	r11, r1\n"
	"	be	.Lfx_end\n"
	"	shr	1, r1\n"                    /* the byte; carry: its high nibble */
	"	movea	1, r11, r11\n"              /* (leaves the carry) */
	"	ld.b	0[r1], r12\n"
	"	bnc	1f\n"
	"	shr	4, r12\n"
	"1:	andi	15, r12, r12\n"
	"	add	r10, r12\n"
	"	ld.b	12[r10], r1\n"              /* its channels */
	"	ld.b	16[r12], r12\n"             /* its LRV value */
	"	st.w	r11, 0[r10]\n"
	"	movhi	0x0100, r0, r11\n"          /* VSU: from channel 5's LRV (0x504) down */
	"2:	shr	1, r1\n"                    /* carry: this channel; zero: no more */
	"	movea	-0x40, r11, r11\n"
	"	bnc	3f\n"
	"	st.b	r12, 0x544[r11]\n"
	"3:	bne	2b\n"
	"	ld.w	8[r10], r10\n"              /* the next sound */
	"	cmp	0, r10\n"
	"	bne	.Lfx\n"
	/* music: a tracker tick when mus_due runs out; then vb_ms */
	".Ltime:\n"
	"	movhi	hi(_vb_irq), r0, r1\n"
	"	ld.h	" VBI_USINC "[r1], r10\n"
	"	ld.w	" VBI_MUSDUE "[r1], r11\n"
	"	ld.h	" VBI_USLEFT "[r1], r12\n"
	"	sub	r10, r11\n"
	"	st.w	r11, " VBI_MUSDUE "[r1]\n"
	"	ble	.Ltick\n"
	".Lms:\n"
	"	sub	r10, r12\n"
	"	ble	.Lms1\n"                    /* a millisecond is over */
	".Lms2:\n"
	"	st.h	r12, " VBI_USLEFT "[r1]\n"
	"	ld.w	0[sp], r10\n"
	"	ld.w	4[sp], r11\n"
	"	ld.w	8[sp], r12\n"
	"	ld.w	12[sp], r1\n"               /* the vector's */
	"	addi	16, sp, sp\n"
	"	reti\n"
	".Lms1:\n"
	"	ld.w	" VBI_MS "[r1], r10\n"
	"1:	add	1, r10\n"
	"	addi	1000, r12, r12\n"
	"	ble	1b\n"
	"	st.w	r10, " VBI_MS "[r1]\n"
	"	br	.Lms2\n"
	/* a sound has played out. The list changes: the rest wait a sample */
	".Lfx_end:\n"
	ISR_CALLC("_vb_snd_end", "	mov	r10, r6\n")
	"	br	.Ltime\n"
	/* a music tick */
	".Ltick:\n"
	ISR_CALLC("_mus_tick", "")
	"	movhi	hi(_vb_irq), r0, r1\n"
	"	ld.h	" VBI_USINC "[r1], r10\n"
	"	ld.h	" VBI_USLEFT "[r1], r12\n"
	"	br	.Lms\n"
	"	.previous\n");
#endif

/* interrupt count x VB_SFX_US, for vb_timer_calibrate() */
unsigned vb_irq_us(void)
{
	unsigned ms, us;
	do {
		ms = vb_ms;
		us = 1000 - vb_irq.us_left;
	} while (ms != vb_ms);
	return ms * 1000 + us;
}

/* ---- setup ---- */

void S_Init(void)
{
	int i, j;
	int start = W_CheckNumForName("DS_START");

#ifndef VBHOST
	{
		extern int vb_timer_calibrate(void);
		int r = vb_timer_calibrate();	/* at the fast rate: nothing plays yet */
		tlr_fast = r;
		tlr_slow = (r + 1) * 6 - 1;
		nactive = 0;
		SET_RATE(0);
	}
#endif
	/* wave memory can be written only with all channels stopped */
	VSU_SSTOP = 1;
	for (j = 0; j < 32; j++)
		VSU_REG(j * 4) = 63;            /* wave 0: constant full level */
	{
		/* waves 1-4: the music's instruments */
		int lw = W_CheckNumForName("MUSWAVES");
		if (lw >= 0) {
			const uint8_t *w = W_POINTLUMPNUM(lw);
			for (j = 0; j < 4 * 32; j++)
				VSU_REG(0x80 + (j >> 5) * 0x80 + (j & 31) * 4) = w[j] & 63;
		}
	}

	for (i = 0; i < NCH; i++) {
		VSU_CH(i, VSU_LRV) = 0x00;
		VSU_CH(i, VSU_FQL) = 0x00;
		VSU_CH(i, VSU_FQH) = 0x07;
		VSU_CH(i, VSU_EV0) = 0xF0;      /* envelope fixed at 15 */
		VSU_CH(i, VSU_EV1) = 0x00;
		VSU_CH(i, VSU_RAM) = 0x00;
		VSU_CH(i, VSU_INT) = 0x80;      /* play, no duration */
		snd[i].data = NULL;
		snd[i].nch = 0;
	}
#ifndef VBHOST
	/* silence is level 8 of 15: rise to it a step every other frame, or
	   start-up thumps */
	{
		extern volatile unsigned vb_gs;
		unsigned g;
		for (j = 1; j <= 8; j++) {
			g = vb_gs;
			while (vb_gs - g < 2) ;
			for (i = 0; i < NCH; i++)
				VSU_CH(i, VSU_LRV) = j * 0x11;
		}
	}
#endif
	for (i = 0; i < NCH; i++)
		VSU_CH(i, VSU_LRV) = IDLE_LRV;

	if (start < 0)
		return;
	for (i = 1; i < NUMSFX; i++) {
		char name[9];
		const char *s = S_sfxnames[i];
		int k, lump;
		if (!s)
			continue;
		name[0] = 'D'; name[1] = 'S';
		for (k = 0; k < 6 && s[k]; k++)
			name[2 + k] = s[k] >= 'a' && s[k] <= 'z' ? s[k] - 32 : s[k];
		name[2 + k] = 0;
		lump = W_CheckNumForName(name);
		if (lump <= start)
			continue;
		sfxdata[i] = W_POINTLUMPNUM(lump);
		sfxlen[i] = W_LumpLength(lump) * 2;
	}
	sound_ok = 1;
}

void S_Clear(void)
{
	int i;
	VB_DI();
	for (i = 0; i < NCH; i++) {
		snd[i].data = NULL;
		snd[i].nch = 0;
		if (i >= sfx_first)             /* 1-3 may be the music's */
			VSU_CH(i, VSU_LRV) = IDLE_LRV;
	}
	if (nactive) {
		nactive = 0;
		SET_RATE(0);
	}
	isnd_sync();
	VB_EI();
}

/* ---- starting sounds ---- */

static void spatialize(const fixed_t *org, int *pvol, int *psep)
{
	mobj_t *listener = players[consoleplayer].mo;
	int dx, dy, dist, vol, sep;
	angle_t angle;

	*pvol = sfxvolume;
	*psep = 128;
	if (!listener || !org)
		return;

	dx = D_abs(org[0] - listener->x);
	dy = D_abs(org[1] - listener->y);
	dist = dx + dy - ((dx < dy ? dx : dy) >> 1);
	if (dist >= S_CLIPPING_DIST) {
		*pvol = 0;
		return;
	}

	angle = R_PointToAngle(listener->x, listener->y, org[0], org[1]);
	if (angle > listener->angle)
		angle = angle - listener->angle;
	else
		angle = angle + (0xffffffff - listener->angle);
	angle >>= ANGLETOFINESHIFT;
	sep = 128 - (FixedMul(S_STEREO_SWING, finesine(angle)) >> FRACBITS);
	if (sep < 0) sep = 0;
	else if (sep > 255) sep = 255;

	if (dist < S_CLOSE_DIST)
		vol = sfxvolume;
	else
		vol = sfxvolume * ((S_CLIPPING_DIST - dist) >> FRACBITS) / S_ATTENUATOR;
	if (vol > sfxvolume)
		vol = sfxvolume;
	*pvol = vol;
	*psep = sep;
}

static void make_tab(uint8_t *tab, int vol, int sep)
{
	/* vol 0..64, sep 0 (left) .. 255 (right) -> per side 0..15 */
	int vl = vol * (256 - sep) / 128, vr = vol * sep / 128, l;
	if (vl > 64) vl = 64;
	if (vr > 64) vr = 64;
	vl = vl * 15 / 64;
	vr = vr * 15 / 64;
	for (l = 0; l < 16; l++) {
		int a = 8 + (l - 8) * vl / 15, b = 8 + (l - 8) * vr / 15;
		tab[l] = (a << 4) | b;
	}
}

int S_HasSound(int id)
{
	return sfxdata[id] != NULL;
}

/* sounds the WAD lacks are replaced by others */
static int substitute(int id)
{
	if (sfxdata[id])
		return id;
	switch (id) {
	case sfx_bospn:  return sfx_popain;
	case sfx_secret: return sfx_getpow;
	case sfx_swtchx: return sfx_swtchn;
	case sfx_skldth:
	case sfx_noway:  return sfx_oof;
	case sfx_ppopai: return sfx_plpain;
	case sfx_ppodth: return sfx_pldeth;
	case sfx_ppoact: return sfx_oof;
	}
	return id;
}

static void share_channels(void);

static void start_sound(mobj_t *mobj, int id, const fixed_t *org)
{
	int vol, sep, i, best = -1;
	vbsnd_t *c;

	if (!sound_ok || id <= 0 || id >= NUMSFX || !sfxvolume)
		return;
	id = substitute(id);
	if (!sfxdata[id])
		return;

	if (mobj && mobj == players[consoleplayer].mo)
		vol = sfxvolume, sep = 128;
	else
		spatialize(org, &vol, &sep);
	if (vol <= 0)
		return;

	/* the same source replaces its own sound; else a free slot (at most one
	   sound per channel); else the quietest, oldest sound */
	for (i = 0; i < NCH; i++)
		if (mobj && snd[i].data && snd[i].mobj == mobj) { best = i; break; }
	if (best < 0 && nactive < NCH - sfx_first)
		for (i = 0; i < NCH; i++)
			if (!snd[i].data) { best = i; break; }
	if (best < 0) {
		for (i = 0; i < NCH; i++)
			if (snd[i].data) { best = i; break; }
		for (i = best + 1; i < NCH; i++)
			if (snd[i].data && (snd[i].vol < snd[best].vol ||
				(snd[i].vol == snd[best].vol && snd[i].started < snd[best].started)))
				best = i;
		if (best < 0 || snd[best].vol > vol)
			return;
	}

	VB_DI();
	c = &snd[best];
	if (c->data)
		c->data = NULL;         /* restarted in place, keeps its channels */
	else {
		c->nch = 0;
		if (nactive++ == 0)
			SET_RATE(1);
	}
	make_tab(vb_isnd[best].tab, vol, sep);
	vb_isnd[best].cur = (uint32_t)(uintptr_t)sfxdata[id] * 2;
	vb_isnd[best].end = vb_isnd[best].cur + sfxlen[id];
	c->mobj = mobj;
	c->sfx = id;
	c->vol = vol;
	c->started = ++startcount;
	c->data = sfxdata[id];
	share_channels();
	VB_EI();
}

/* Give each playing sound its share of the channels from sfx_first up:
   free ones first, then from whoever holds the most; louder sounds get the
   odd ones. Interrupts off; a channel changing hands takes its new sound's
   value at the next sample. */
static void share_channels(void)
{
	int owner[NCH], want[NCH], order[NCH];
	int i, j, k, n = 0, pool = NCH - sfx_first;

	for (i = 0; i < NCH; i++)
		owner[i] = -1;
	for (i = 0; i < NCH; i++) {
		if (!snd[i].data) {
			snd[i].nch = 0;
			continue;
		}
		for (k = 0; k < snd[i].nch; k++)
			owner[(snd[i].lrv[k] - &VSU_REG(0x404)) / 0x40] = i;
		order[n++] = i;
	}
	if (!n) {
		isnd_sync();
		return;
	}
	/* loudest (then newest) first */
	for (i = 1; i < n; i++)
		for (j = i; j > 0; j--) {
			vbsnd_t *x = &snd[order[j]], *y = &snd[order[j - 1]];
			if (x->vol > y->vol || (x->vol == y->vol && x->started > y->started)) {
				k = order[j]; order[j] = order[j - 1]; order[j - 1] = k;
			} else
				break;
		}
	for (i = 0; i < NCH; i++)
		want[i] = 0;
	for (i = 0; i < n; i++)
		want[order[i]] = i < pool ? pool / n + (i < pool % n) : 0;

	/* take away channels over the share (the last taken) */
	for (i = 0; i < NCH; i++) {
		vbsnd_t *x = &snd[i];
		while (x->data && x->nch > want[i]) {
			volatile uint8_t *r = x->lrv[--x->nch];
			owner[(r - &VSU_REG(0x404)) / 0x40] = -1;
		}
	}
	/* hand out the free ones */
	for (i = 0; i < n; i++) {
		vbsnd_t *x = &snd[order[i]];
		for (j = sfx_first; j < NCH && x->nch < want[order[i]]; j++)
			if (owner[j] < 0) {
				owner[j] = order[i];
				x->lrv[x->nch++] = &VSU_REG(0x404 + j * 0x40);
			}
	}
	/* idle channels sit at the silent level */
	for (j = sfx_first; j < NCH; j++)
		if (owner[j] < 0)
			VSU_REG(0x404 + j * 0x40) = IDLE_LRV;
	/* the interrupt's view: channel masks and the playing list */
	for (i = 0; i < NCH; i++) {
		int m = 0;
		for (k = 0; k < snd[i].nch; k++)
			m |= ISND_CH((snd[i].lrv[k] - &VSU_REG(0x404)) / 0x40);
		vb_isnd[i].mask = m;
	}
	isnd_sync();
}

void S_StartSound(mobj_t *mobj, int sound_id)
{
	fixed_t org[2];
	if (mobj) {
		org[0] = mobj->x; org[1] = mobj->y;
		start_sound(mobj, sound_id, org);
	} else
		start_sound(NULL, sound_id, NULL);
}

void S_StartFixedSound(int sound_id, fixed_t *origin)
{
	start_sound(NULL, sound_id, origin);
}

/* ---- music ---- */

/* channel registers */
#define CHR(ch, o) VSU_REG(0x400 + (ch) * 0x40 + (o))

static void mus_set_lrv(int v)
{
	int ch = v < MUS_NV ? v : NOISE_CH, x = mus_lrv[v];
	CHR(ch, VSU_LRV) = (mus_vtab[x >> 4] << 4) | mus_vtab[x & 15];
}

static void mus_volume(void)
{
	/* full volume is 10/15 of a channel, so the effects stay on top */
	int i;
	mus_vol = musicvolume;
	for (i = 0; i < 16; i++)
		mus_vtab[i] = (i * mus_vol * 10 + 15 * 32) / (15 * 64);
	for (i = 0; i <= MUS_NV; i++)
		mus_set_lrv(i);
}

static void mus_seek(const uint8_t *stream)
{
	zx0_t z = ZX0_INIT(stream);
	mus_z = z;
	mus_out = mus_left = 0;
	mus_wait = 0;
}

/* the stream's next byte */
static unsigned mus_byte(void)
{
	unsigned c;
	if (!mus_left) {
		if (!(mus_left = zx0_next(&mus_z)))
			return 0xFF;    /* past the packed data: the end byte */
		mus_src = mus_out - mus_z.offset;
	}
	mus_left--;
	if (mus_z.state == ZX0_LITERALS)
		c = *mus_z.in++;
	else
		c = mus_ring[mus_src++ & (MUS_RING - 1)];
	mus_ring[mus_out++ & (MUS_RING - 1)] = c;
	return c;
}

static void mus_silence(void)
{
	int v;
	for (v = 0; v < MUS_NV; v++)
		CHR(v, VSU_EV0) = 0;
	CHR(NOISE_CH, VSU_EV0) = 0;
	CHR(NOISE_CH, VSU_EV1) = 0;
}

/* from the timer interrupt, when mus_due has run out: a tracker tick, and
   the time to the next. With no music nothing is due: the count then runs
   out after 36 minutes, to no effect. */
static void mus_tick(void)
{
	if (mus_on)
		mus_step();
	if (mus_on)
		mus_due += mus_tick_us;
	else
		mus_due = MUS_NEVER;
}

/* one tracker tick */
static void mus_step(void)
{
	if (mus_wait) {
		mus_wait--;
		return;
	}
	for (;;) {
		unsigned c = mus_byte();
		if (c < 0x40) {
			mus_wait = c;
			break;
		}
		if (c < 0x80) {
			int v = c & 7;
			mus_lrv[v] = mus_byte();
			mus_set_lrv(v);
			continue;
		}
		if (c == 0xFE) {
			c = mus_byte();
			mus_tick_us = c | mus_byte() << 8;
			continue;
		}
		if (c == 0xFF) {
			/* the end of the part before the loop (at mus_loop), or
			   of the song */
			if (mus_z.in <= mus_loop || mus_looping)
				mus_seek(mus_loop);
			else {
				mus_silence();
				mus_on = 0;
				return;
			}
			continue;
		}
		{
			int v = (c >> 4) & 7, ch = v < MUS_NV ? v : NOISE_CH;
			if (c & 1) {
				CHR(ch, VSU_FQL) = mus_byte();
				CHR(ch, VSU_FQH) = mus_byte();
			}
			if (c & 2)
				CHR(ch, VSU_EV0) = mus_byte();
			if (c & 4) {
				if (ch == NOISE_CH)
					CHR(ch, VSU_EV1) = mus_byte();
				else
					CHR(ch, VSU_RAM) = mus_byte();
			}
			if (c & 8)
				CHR(ch, VSU_INT) = 0x80;
		}
	}
}

/* move channels [a, b)'s silent level between 0 and 8, a step every other
   frame, so handing them over doesn't thump */
static void ramp_idle(int a, int b, int up)
{
#ifndef VBHOST
	extern volatile unsigned vb_gs;
	int j, i;
	for (j = 1; j <= 8; j++) {
		unsigned g = vb_gs;
		while (vb_gs - g < 2) ;
		for (i = a; i < b; i++)
			CHR(i, VSU_LRV) = (up ? j : 8 - j) * 0x11;
	}
#endif
}

/* channels 1-3 and the noise channel to the music, or back to the effects */
static void mus_take_channels(int take)
{
	int i;
	if (take == (sfx_first == MUS_NV))
		return;
	VB_DI();
	mus_on = 0;
	for (i = 0; i < NCH; i++) {          /* effects stop: their channels change */
		if (snd[i].data) {
			snd[i].data = NULL;
			if (--nactive == 0)
				SET_RATE(0);
		}
		snd[i].nch = 0;
		if (i >= sfx_first)
			CHR(i, VSU_LRV) = IDLE_LRV;
	}
	isnd_sync();
	VB_EI();
	if (take) {
		for (i = 0; i < MUS_NV; i++)
			CHR(i, VSU_EV0) = 0xF0;
		ramp_idle(0, MUS_NV, 0);
		for (i = 0; i < MUS_NV; i++) {
			CHR(i, VSU_EV0) = 0;
			CHR(i, VSU_EV1) = 0;
			CHR(i, VSU_RAM) = 1;
		}
		CHR(NOISE_CH, VSU_EV0) = 0;
		CHR(NOISE_CH, VSU_EV1) = 0;
		CHR(NOISE_CH, VSU_INT) = 0x80;
		sfx_first = MUS_NV;
	} else {
		mus_silence();
		for (i = 0; i < MUS_NV; i++) {
			CHR(i, VSU_LRV) = 0;
			CHR(i, VSU_RAM) = 0;
			CHR(i, VSU_EV0) = 0xF0;
			CHR(i, VSU_EV1) = 0;
			CHR(i, VSU_INT) = 0x80;
		}
		ramp_idle(0, MUS_NV, 1);
		sfx_first = 0;
	}
}

/* the song asked for last, for Options > Audio > Music to restart */
static int mus_want = -1, mus_want_looping;

static void start_song(int lump, int looping)
{
	const uint8_t *h;
	int i;
	if (!sound_ok || lump < 0)
		return;
	h = W_POINTLUMPNUM(lump);
	if (h[0] != 'V' || h[1] != 'B' || h[2] != 'M' || h[3] != 'S')
		return;
	mus_want = lump;
	mus_want_looping = looping;
	if (h == mus_lump && mus_on)
		return;                         /* already playing: carry on */
	S_StopSong();
	if (!musicvolume || musictype == mustype_none) {
		mus_take_channels(0);           /* music off: all channels to the effects */
		return;
	}
	mus_take_channels(1);
	VB_DI();
	mus_lump = h;
	mus_loop = h + (h[4] | h[5] << 8);
	mus_looping = looping;
	for (i = 0; i <= MUS_NV; i++)
		mus_lrv[i] = 0xFF;
	mus_volume();
	mus_seek(h + 8);
	mus_due = 0;                        /* first tick at the next interrupt */
	mus_on = 1;
	VB_EI();
}

/* Options > Audio > Music: off gives the music's channels to the effects;
   on restarts the level's song (not one that plays once) */
ATTR_LATE_CODE void S_SetMusicType(int t)
{
	if (t == musictype)
		return;
	musictype = t;
	if (t == mustype_none) {
		S_StopSong();
		mus_take_channels(0);
	} else if (mus_want >= 0 && mus_want_looping)
		start_song(mus_want, 1);
}

void S_StartSong(int musiclump, int looping)
{
	start_song(musiclump, looping);
}

void S_StartSongByName(const char *name, int looping)
{
	if (name && *name)
		start_song(W_CheckNumForName(name), looping);
}

/* DMAPINFO's "music" by name: none, the level's tune comes by map number */
int S_SongForName(const char *str)
{
	return -1;
}

/* a level's tune, by map number */
int S_SongForMapnum(int mapnum)
{
	/* by MAPNAMES number (tools/mk32xvbwad.py): Resurrection's tunes
	   (E2M5 plays E1M7's, as in Doom) */
	static const char *const songs[] = {
		"D_E1M1", "D_E1M1", "D_E1M2", "D_E1M3", "D_E1M4", "D_E1M5", "D_E1M6", "D_E1M7",
		"D_E1M8", "D_E2M1", "D_E2M2", "D_E2M3", "D_E2M4", "D_E1M7", "D_E2M6", "D_E2M7",
		"D_E2M8", "D_E2M9", "D_E3M2", "D_E3M3", "D_E1M8", "D_E1M7", "D_E1M6", "D_E2M7",
		"D_E3M8", "D_E1M9", "D_E2M9", "D_E1M9" };
	int l = -1;
	if (mapnum > 0 && mapnum < (int)(sizeof(songs) / sizeof(songs[0])))
		l = W_CheckNumForName(songs[mapnum]);
	if (l < 0)
		l = W_CheckNumForName("D_E1M1");
	return l;
}

void S_StopSong(void)
{
	VB_DI();
	if (mus_on) {
		mus_on = 0;
		mus_silence();
	}
	VB_EI();
}

void S_UpdateSounds(void)
{
	int i;
	if (mus_on && mus_vol != musicvolume) {
		VB_DI();
		mus_volume();
		VB_EI();
	}
	/* channels of sounds that ended go to the ones still playing */
	for (i = 0; i < NCH; i++)
		if (snd[i].data) {
			VB_DI();
			share_channels();
			VB_EI();
			break;
		}
}

int S_PreUpdateSounds(void)
{
	int i, n = 0;
	for (i = 0; i < NCH; i++)
		if (snd[i].data)
			n++;
	return n;
}
