/* vbsound.c - sound effects on the Virtual Boy VSU
 *
 * The VSU has no sample playback, so samples are played as 4-bit PCM by
 * writing each sample to a channel's left/right volume register while the
 * channel plays a constant (DC) waveform, from the timer interrupt
 * (vb_timer_isr, 4.2 kHz while sounds play). Channels 1-5 are shared out
 * among the sounds playing: a sound drives all of its channels with the
 * same value, so they add up in step (one sound alone uses all five, 2.5x
 * the level of two).
 * Mixing costs nothing and every sound keeps its own stereo position.
 * A new sound takes channels from the sound holding the most; channels of
 * a finished sound go to the others at the next S_UpdateSounds().
 *
 * Music (D_* lumps from tools/it2vb.py) takes channels 1-3 and the noise
 * channel while it plays; sound effects then share channels 4-5. The music
 * lumps are streams of register changes per tracker tick, replayed from the
 * same timer interrupt. A song is one stream (two where it loops back to a
 * later order position), LZSS-packed and unpacked a byte at a time as it
 * plays, through a ring of the last MUS_RING bytes.
 *
 * Sample lumps (DS*) are made by tools/mk32xvbwad.py: two samples per byte,
 * the first in the low nibble, each a level 0..15 with 8 as silence.
 * Silence maps to 8 on both sides whatever the volume, so starting and
 * stopping sounds does not click.
 */
#include "doomdef.h"
#include "p_local.h"


#include "vbport.h"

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
volatile unsigned vb_ms;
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
static int sfx_first;               /* first channel for sound effects (MUS_NV while music owns 1-3) */

/* music */
static const uint8_t *mus_lump;     /* playing song, NULL: none */
#define MUS_RING 1024               /* tools/it2vb.py's MUS_WINDOW */
static uint8_t mus_ring[MUS_RING];  /* the stream's last bytes, for its matches */
static const uint8_t *mus_in;       /* next packed byte */
static unsigned mus_out;            /* bytes unpacked from this stream */
static unsigned mus_src, mus_run;   /* a match: ring position, bytes still to copy */
static unsigned mus_flags;          /* flag bits left, above them a 1 */
volatile uint8_t vb_mus_on;          /* read by the timer interrupt */
#define mus_on vb_mus_on
static const uint8_t *mus_loop;     /* the stream it repeats */
static int mus_looping, mus_wait;
unsigned vb_mus_acc[2] = { 0, 31250 }; /* microseconds towards the next tick, per tick: the interrupt reads both */
#define mus_acc vb_mus_acc[0]
#define mus_tick_us vb_mus_acc[1]
static uint8_t mus_lrv[MUS_NV + 1];
static uint8_t mus_vtab[16];
static int mus_vol = -1;
static void mus_tick(void) __attribute__((used, noinline));

extern VINT sfxvolume;

/* ---- interrupt side ---- */

/* What the timer interrupt reads and advances, one per sound slot. The
   playing ones are listed in vb_isnd_list; the main code changes both only
   with interrupts off. */
typedef struct {
	const uint8_t *p;       /* 0: the byte holding the next sample */
	uint16_t left;          /* 4: samples left; odd: the next is p's high nibble */
	uint8_t mask;           /* 6: channels it drives (bit j: channel j) */
	uint8_t pad;
	uint8_t tab[16];        /* 8: sample level -> LRV register value */
} isnd_t;
isnd_t vb_isnd[NCH];
isnd_t *vb_isnd_list[NCH + 1];          /* NULL-terminated */

/* With no sound playing the timer runs 6x slower (it still keeps vb_ms). */
extern volatile unsigned vb_ms;
static int nactive;                     /* sounds playing */
volatile uint16_t vb_us_acc;            /* microseconds towards the next vb_ms */
uint16_t vb_us_inc = VB_SFX_US;         /* microseconds per interrupt */
static uint8_t tlr_fast = VB_SFX_US / 20 - 1, tlr_slow = VB_SFX_US / 20 * 6 - 1;

#ifdef VBHOST
#define SET_RATE(fast)
#else
#define SET_RATE(fast) do { \
	HW_TLR = (fast) ? tlr_fast : tlr_slow; \
	vb_us_inc = (fast) ? VB_SFX_US : VB_SFX_US * 6; \
} while (0)
#endif

static void isnd_sync(void)
{
	int i, n = 0;
	for (i = 0; i < NCH; i++)
		if (snd[i].data)
			vb_isnd_list[n++] = &vb_isnd[i];
	vb_isnd_list[n] = NULL;
}

/* from the timer interrupt: e has played out */
void vb_snd_end(isnd_t *e) __attribute__((used));
void vb_snd_end(isnd_t *e)
{
	vbsnd_t *c = &snd[e - vb_isnd];
	int j;
	for (j = 0; j < NCH; j++)
		if (e->mask & (1 << j))
			VSU_REG(0x404 + j * 0x40) = IDLE_LRV;
	e->mask = 0;
	c->data = NULL;
	c->nch = 0;             /* its channels are free again */
	if (--nactive == 0)
		SET_RATE(0);
	isnd_sync();
}

#ifndef VBHOST
/* The timer interrupt, at the sample rate (4.2 kHz while sounds play), so
   it is written to keep register saves and memory loads few. The vector has
   pushed r1; r10-r13 are saved here. Each playing sound writes its next
   sample's LRV value to its channels. The rare calls into C (a sound ended,
   a music tick) save what a C function may change. */
#define ISR_CALLC(fn, arg) \
	"	addi	-48, sp, sp\n" \
	"	st.w	r6, 0[sp]\n	st.w	r7, 4[sp]\n	st.w	r8, 8[sp]\n	st.w	r9, 12[sp]\n" \
	"	st.w	r14, 16[sp]\n	st.w	r15, 20[sp]\n	st.w	r16, 24[sp]\n	st.w	r17, 28[sp]\n" \
	"	st.w	r18, 32[sp]\n	st.w	r19, 36[sp]\n	st.w	r30, 40[sp]\n	st.w	lp, 44[sp]\n" \
	arg \
	"	jal	" fn "\n" \
	"	ld.w	0[sp], r6\n	ld.w	4[sp], r7\n	ld.w	8[sp], r8\n	ld.w	12[sp], r9\n" \
	"	ld.w	16[sp], r14\n	ld.w	20[sp], r15\n	ld.w	24[sp], r16\n	ld.w	28[sp], r17\n" \
	"	ld.w	32[sp], r18\n	ld.w	36[sp], r19\n	ld.w	40[sp], r30\n	ld.w	44[sp], lp\n" \
	"	addi	48, sp, sp\n"
#define ISR_CH(off) \
	"	shr	1, r11\n" \
	"	bnc	1f\n" \
	"	st.b	r13, " off "[r12]\n" \
	"1:\n"
__asm__(
	"	.section .text.vb_timer_irq, \"ax\"\n"
	"	.align	1\n"
	"	.global	_vb_timer_isr\n"
	"_vb_timer_isr:\n"
	"	addi	-16, sp, sp\n"
	"	st.w	r10, 0[sp]\n"
	"	st.w	r11, 4[sp]\n"
	"	st.w	r12, 8[sp]\n"
	"	st.w	r13, 12[sp]\n"
	/* the zero flag cannot be cleared while the counter still reads 0, as
	   it does now: dropping the interrupt enable clears it */
	"	movhi	0x0200, r0, r10\n"
	"	movea	0x11, r0, r11\n"            /* T_ENB | T_CLKSEL */
	"	st.b	r11, 0x20[r10]\n"
	"	movea	0x19, r0, r11\n"            /* T_ENB | T_INTENB | T_CLKSEL */
	"	st.b	r11, 0x20[r10]\n"
	/* sound effects */
	"	movhi	hi(_vb_isnd_list), r0, r1\n"
	"	movea	lo(_vb_isnd_list), r1, r1\n"
	"	ld.w	0[r1], r10\n"
	"	cmp	0, r10\n"
	"	be	.Lfx_done\n"
	".Lfx_next:\n"
	"	ld.h	4[r10], r11\n"              /* samples left */
	"	cmp	0, r11\n"
	"	be	.Lfx_end\n"
	"	add	-1, r11\n"
	"	st.h	r11, 4[r10]\n"
	"	ld.w	0[r10], r12\n"
	"	ld.b	0[r12], r13\n"
	"	andi	1, r11, r0\n"               /* was odd: the high nibble, then the next byte */
	"	bne	1f\n"
	"	shr	4, r13\n"
	"	add	1, r12\n"
	"	st.w	r12, 0[r10]\n"
	"1:\n"
	"	andi	15, r13, r13\n"
	"	add	r10, r13\n"
	"	ld.b	8[r13], r13\n"              /* its LRV value */
	"	ld.b	6[r10], r11\n"              /* its channels */
	"	movhi	0x0100, r0, r12\n"          /* VSU */
	ISR_CH("0x404") ISR_CH("0x444") ISR_CH("0x484") ISR_CH("0x4c4") ISR_CH("0x504")
	"	add	4, r1\n"
	"	ld.w	0[r1], r10\n"
	"	cmp	0, r10\n"
	"	bne	.Lfx_next\n"
	"	br	.Lfx_done\n"
	".Lfx_end:\n"                         /* the list changes: the others wait a sample */
	ISR_CALLC("_vb_snd_end", "	mov	r10, r6\n")
	".Lfx_done:\n"
	/* music: a tracker tick every mus_tick_us */
	"	movhi	hi(_vb_mus_on), r0, r10\n"
	"	ld.b	lo(_vb_mus_on)[r10], r10\n"
	"	cmp	0, r10\n"
	"	be	.Lms\n"
	"	movhi	hi(_vb_us_inc), r0, r12\n"
	"	ld.h	lo(_vb_us_inc)[r12], r12\n"
	"	movhi	hi(_vb_mus_acc), r0, r10\n"
	"	movea	lo(_vb_mus_acc), r10, r10\n"
	"	ld.w	0[r10], r11\n"
	"	add	r12, r11\n"
	"	ld.w	4[r10], r13\n"              /* mus_tick_us */
	"	cmp	r13, r11\n"
	"	bc	1f\n"                        /* below: no tick yet */
	"	sub	r13, r11\n"
	"	st.w	r11, 0[r10]\n"
	ISR_CALLC("_mus_tick", "")
	"	br	.Lms\n"
	"1:\n"
	"	st.w	r11, 0[r10]\n"
	/* vb_ms */
	".Lms:\n"
	"	movhi	hi(_vb_us_inc), r0, r12\n"
	"	ld.h	lo(_vb_us_inc)[r12], r12\n"
	"	movhi	hi(_vb_us_acc), r0, r10\n"
	"	movea	lo(_vb_us_acc), r10, r10\n"
	"	ld.h	0[r10], r11\n"
	"	add	r12, r11\n"
	"	movea	1000, r0, r12\n"
	"	cmp	r12, r11\n"
	"	bc	2f\n"                        /* below a millisecond */
	"	movhi	hi(_vb_ms), r0, r13\n"
	"	movea	lo(_vb_ms), r13, r13\n"
	"1:\n"
	"	sub	r12, r11\n"
	"	ld.w	0[r13], r1\n"
	"	add	1, r1\n"
	"	st.w	r1, 0[r13]\n"
	"	cmp	r12, r11\n"
	"	bnc	1b\n"
	"2:\n"
	"	st.h	r11, 0[r10]\n"
	"	ld.w	0[sp], r10\n"
	"	ld.w	4[sp], r11\n"
	"	ld.w	8[sp], r12\n"
	"	ld.w	12[sp], r13\n"
	"	addi	16, sp, sp\n"
	"	ld.w	0[sp], r1\n"
	"	add	4, sp\n"
	"	reti\n"
	"	.previous\n");
#endif

/* interrupt count x VB_SFX_US, for vb_timer_calibrate() */
unsigned vb_irq_us(void)
{
	unsigned ms, us;
	do {
		ms = vb_ms;
		us = vb_us_acc;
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
	/* the waveform memory can only be written with all channels stopped */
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
	/* "silence" is a DC level (8 of 15): raise it a step every other frame
	   so starting up does not thump */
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

/* sounds the WAD lacks are replaced by others, as on the 32X */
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

	/* the same source replaces its own sound; else a free slot (one sound
	   per channel at most); else the quietest, oldest sound */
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
	vb_isnd[best].p = sfxdata[id];
	vb_isnd[best].left = sfxlen[id];
	c->mobj = mobj;
	c->sfx = id;
	c->vol = vol;
	c->started = ++startcount;
	c->data = sfxdata[id];
	share_channels();
	VB_EI();
}

/* Give every playing sound its share of the channels from sfx_first up
   (all five, or 4-5 while music plays): free channels
   first, then from whoever holds the most. Louder sounds get the odd ones.
   Called with interrupts off; a channel changing hands takes its new
   sound's value at the next sample. */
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

	/* take away what is over the share (the last ones taken) */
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
			m |= 1 << ((snd[i].lrv[k] - &VSU_REG(0x404)) / 0x40);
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

void S_StartPositionedSound(mobj_t *mobj, int sound_id, getsoundpos_t getpos)
{
	fixed_t org[2];
	if (getpos && mobj) {
		getpos(mobj, org);
		start_sound(mobj, sound_id, org);
	} else
		S_StartSound(mobj, sound_id);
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
	/* the slider's full scale is 10/15 of a channel: the effects stay on top */
	int i;
	mus_vol = musicvolume;
	for (i = 0; i < 16; i++)
		mus_vtab[i] = (i * mus_vol * 10 + 15 * 32) / (15 * 64);
	for (i = 0; i <= MUS_NV; i++)
		mus_set_lrv(i);
}

static void mus_seek(const uint8_t *stream)
{
	mus_in = stream;
	mus_out = mus_run = mus_flags = 0;
	mus_wait = 0;
}

/* the stream's next byte (LZSS as engine/liblzss: flag bit 1 = a match of
   distance - 1 (12 bits) and length - 1 (4 bits)) */
static unsigned mus_byte(void)
{
	unsigned c;
	if (mus_run) {
		mus_run--;
		c = mus_ring[mus_src++ & (MUS_RING - 1)];
	} else {
		if (mus_flags <= 1)
			mus_flags = *mus_in++ | 0x100;
		if (mus_flags & 1) {
			const uint8_t *in = mus_in;
			mus_src = mus_out - ((in[0] << 4 | in[1] >> 4) + 1);
			mus_run = in[1] & 15;
			mus_in = in + 2;
			c = mus_ring[mus_src++ & (MUS_RING - 1)];
		} else
			c = *mus_in++;
		mus_flags >>= 1;
	}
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

/* one tracker tick, from the timer interrupt */
static void mus_tick(void)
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
			/* the end of the part before the loop (which ends at
			   mus_loop), or of the song */
			if (mus_in <= mus_loop || mus_looping)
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

/* move the "silent" DC level of channels [a, b) between 0 and 8 a step every
   other frame, as at power-up, so handing channels over does not thump */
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

/* the song the game asked for last, so that Options > Audio > Music can
   start it again */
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
	mus_acc = mus_tick_us;              /* first tick at the next interrupt */
	mus_on = 1;
	VB_EI();
}

/* Options > Audio > Music: off gives the music's channels to the effects;
   on starts the level's song again (a song that plays once doesn't) */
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

void S_StartSong(int musiclump, int looping, int cdtrack)
{
	start_song(musiclump, looping);
}

void S_StartSongByName(const char *name, int looping, int cdtrack)
{
	if (name && *name)
		start_song(W_CheckNumForName(name), looping);
}

/* a level's tune, by map number */
int S_SongForMapnum(int mapnum)
{
	/* tools/mk32xvbwad.py's MAPNAMES numbers, the tunes Resurrection gives
	   them (E2M5: E1M7's, as in Doom) */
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
