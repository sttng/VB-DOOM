/*
  vbsys.c - Virtual Boy system layer for d32xr

  Replaces the 32X layer (marsnew.c, marsonly.c): the "secondary SH-2"
  jobs run in turn, 64-bit divides, memory layout, timing, controls, frame
  pacing, HUD messages, errors, and the hardware timing test.
*/

#include "doomdef.h"
#include "r_local.h"
#include "mars.h"
#include "vbport.h"
#include <stdarg.h>

/* ------------------------------------------------------------------------ */
/* fake 32X COMM registers + secondary CPU */

volatile uint32_t vb_comm4, vb_comm6;
vb_divu_t vb_divu;

typedef struct { uint32_t v[8]; } vb_tls_t;
static vb_tls_t tls_pri, tls_sec;
uint32_t *vb_tls = tls_pri.v;

static int sec_running;

void vb_run_secondary(void)
{
	int cmd;
	uint32_t *savetls;

	if (sec_running)
		return;

	cmd = MARS_SYS_COMM4;
	if (cmd == MARS_SECCMD_NONE)
		return;

	sec_running = 1;
	savetls = vb_tls;
	vb_tls = tls_sec.v;

	switch (cmd) {
	case MARS_SECCMD_R_WALL_PREP_NODRAW:
		Mars_Sec_R_Setup();
		Mars_Sec_R_WallPrep();
		break;
	case MARS_SECCMD_R_WALL_PREP:
		Mars_Sec_R_Setup();
		Mars_Sec_R_WallPrep();
		Mars_Sec_R_SegCommands();
		Mars_Sec_R_PreDrawPlanes();
		break;
	case MARS_SECCMD_R_DRAW_PLANES:
		Mars_Sec_R_DrawPlanes();
		Mars_Sec_R_SpritePrep();
		break;
	case MARS_SECCMD_R_DRAW_SPRITES:
		Mars_Sec_R_DrawSprites();
		break;
	case MARS_SECCMD_M_ANIMATE_FIRE:
		Mars_Sec_M_AnimateFire();
		break;
	case MARS_SECCMD_AM_DRAW:
		Mars_Sec_AM_Drawer();
		break;
	case MARS_SECCMD_P_SIGHT_CHECKS:
		Mars_Sec_P_CheckSights();
		break;
	default:
		break;
	}

	vb_tls = savetls;
	MARS_SYS_COMM4 = MARS_SECCMD_NONE;
	sec_running = 0;
}

/* unsigned 64/32 -> 32 divide with u1 < v (Hacker's Delight divlu), using
   only 32-bit divides: the V810 has no 64-bit divide and libgcc's
   __divdi3 is slow */
static uint32_t divlu(uint32_t u1, uint32_t u0, uint32_t v)
{
	const uint32_t b = 65536;
	uint32_t un1, un0, vn1, vn0, q1, q0, un32, un21, un10, rhat;
	int s = 0;

	if (!(v & 0xffff0000)) { s += 16; v <<= 16; }
	if (!(v & 0xff000000)) { s += 8; v <<= 8; }
	if (!(v & 0xf0000000)) { s += 4; v <<= 4; }
	if (!(v & 0xc0000000)) { s += 2; v <<= 2; }
	if (!(v & 0x80000000)) { s += 1; v <<= 1; }

	vn1 = v >> 16;
	vn0 = v & 0xffff;
	un32 = s ? (u1 << s) | (u0 >> (32 - s)) : u1;
	un10 = u0 << s;
	un1 = un10 >> 16;
	un0 = un10 & 0xffff;

	q1 = un32 / vn1;
	rhat = un32 - q1 * vn1;
	while (q1 >= b || q1 * vn0 > b * rhat + un1) {
		q1--;
		rhat += vn1;
		if (rhat >= b) break;
	}
	un21 = un32 * b + un1 - q1 * v;

	q0 = un21 / vn1;
	rhat = un21 - q0 * vn1;
	while (q0 >= b || q0 * vn0 > b * rhat + un0) {
		q0--;
		rhat += vn1;
		if (rhat >= b) break;
	}
	return q1 * b + q0;
}

const uint8_t vb_bitlen8[256] = {0,1,2,2,3,3,3,3,4,4,4,4,4,4,4,4,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,6,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8};

int32_t vb_div64(int32_t hi, uint32_t lo, int32_t d)
{
	uint32_t uh, ul, ud, q;
	int neg;

	if (d == 0)
		return hi < 0 ? (int32_t)0x80000000 : 0x7fffffff;

	neg = (hi < 0) ^ (d < 0);
	uh = hi; ul = lo;
	if (hi < 0) {
		ul = -lo;
		uh = ~(uint32_t)hi + (lo == 0);
	}
	ud = d < 0 ? -(uint32_t)d : (uint32_t)d;

	if (uh >= ud)
		return neg ? (int32_t)0x80000000 : 0x7fffffff;
	if (uh == 0)
		q = ul / ud;
	else
		q = divlu(uh, ul, ud);
	if (neg)
		return q > 0x80000000u ? (int32_t)0x80000000 : -(int32_t)q;
	return q > 0x7fffffffu ? 0x7fffffff : (int32_t)q;
}

/* ------------------------------------------------------------------------ */
/* fixed point */

/* (a << 16) / b, exact, with the V810's 32-bit divide: one divide when a
   is small, else the integer part and then the 16 fraction bits in as few
   steps as the divisor's size allows (two for divisors under 256.0). Very
   large divisors (>= 4096.0) take the long divide. Same results as the
   64-bit divide, which game logic and demos depend on. */
fixed_t FixedDiv(fixed_t a, fixed_t b)
{
	uint32_t ua = D_abs(a), ub = D_abs(b), q, r;
	int k, left;

	if ((ua >> 14) >= ub)
		return (a ^ b) < 0 ? D_MININT : D_MAXINT;
	if (ua < 0x8000)
		q = (ua << 16) / ub;
	else {
		k = 32 - (ub >> 16 ? (ub >> 24 ? 24 + vb_bitlen8[ub >> 24] : 16 + vb_bitlen8[ub >> 16])
		                   : (ub >> 8 ? 8 + vb_bitlen8[ub >> 8] : vb_bitlen8[ub]));
		if (k < 4)
			return vb_div64(a >> 16, (uint32_t)a << 16, b);
		q = ua / ub;
		r = ua - q * ub;
		left = 16;
		do {
			int s = k < left ? k : left;
			uint32_t d;
			r <<= s;
			d = r / ub;
			r -= d * ub;
			q = (q << s) | d;
			left -= s;
		} while (left);
	}
	return (a ^ b) < 0 ? -(int32_t)q : (int32_t)q;
}

fixed_t IDiv(fixed_t a, fixed_t b)
{
	if (b == 0)
		return 0;
	return a / b;
}

/* ------------------------------------------------------------------------ */
/* memory */


byte *I_ZoneBase(int *size)
{
	*size = VB_ZONE_SIZE;
	return (byte *)VB_ZONE_BASE;
}

/* renderer work area: kept in fast WRAM */
static uint32_t workbuf[VB_WORKBUF_SIZE / 4];
static byte *workbuf_high = NULL;

byte *I_WorkBuffer(void)
{
	if (workbuf_high == NULL)
		workbuf_high = (byte *)workbuf;
	return (byte *)(((uintptr_t)workbuf_high + 3) & ~3);
}

/* what is left of the work buffer past I_WorkBuffer() */
int I_WorkBufferFree(void)
{
	return (byte *)workbuf + sizeof(workbuf) - I_WorkBuffer();
}

void I_FreeWorkBuffer(void)
{
	workbuf_high = NULL;
}

byte *I_AllocWorkBuffer(int size)
{
	byte *b = I_WorkBuffer();
	workbuf_high = b + size;
	if (workbuf_high > (byte *)workbuf + sizeof(workbuf))
		I_Error("workbuf overflow %d", (int)(workbuf_high - (byte *)workbuf));
	return b;
}

void I_ClearWorkBuffer(int len)
{
	D_memset(I_WorkBuffer(), 0, len);
}

/* level-setup scratch: the left back framebuffer and the CHR block after it */
byte *I_TempBuffer(int size)
{
	byte *b;
	vb_wait_back();
	b = (byte *)VB_TEMP_BASE;
	if (size > VB_TEMP_SIZE)
		I_Error("I_TempBuffer %d", size);
	D_memset(b, 0, size);
	return b;
}

byte *I_WadBase(void)
{
	return vb_wadbase;
}

/* ------------------------------------------------------------------------ */
/* globals the 32X layer used to own */

VINT vb_showfps;      /* Options > Video > Show fps */
int vb_prof[3];       /* this frame's game logic, 3D view, wait for the display (20 us units) */
VINT COLOR_WHITE = 4;
VINT COLOR_BLACK = 0;
VINT debugmode = DEBUGMODE_NONE;
boolean debugscreenactive = false;
VINT lasttics = 0;
static int lastticcount = 0;
VINT sfxvolume = 64, musicvolume = 64;
VINT sfxdriver = 0, musictype = 0;
char spcmDir[9] = "";
uint16_t mars_framebuffer_height = 224;
uint16_t mars_refresh_hz = 60;
uint16_t mars_cd_ok = 0;

/* ------------------------------------------------------------------------ */
/* init */

extern VINT alwaysrun, handedness;
void ReadEEProm(void);
void C_Init(void)
{
	ticrate = 4; /* 60 Hz counts from the display's frame interrupt (vbhal.c) */
	viewportNum = R_DefaultViewportSize();
	ticsperframe = MINTICSPERFRAME;
	detailmode = DETAILMODE_DEFAULT;
	lowres = false;
	alwaysrun = 0;
	ReadEEProm();
#ifdef VB_BENCH
	/* make EXTRA="-DVB_AUTOSTART -DVB_BENCH -DBENCH_LOW=1": the same
	   code, in Low detail */
	if (vb_bench_cfg[0])
		lowres = true;
#endif
#ifdef VBHOST
	{
		/* test switches: LOWRES (Low detail), FLATS=0..2 (simple, low-res,
		   high-res), MONO (3D off), ALWAYSRUN */
		extern char *getenv(const char *);
		extern int atoi(const char *);
		if (getenv("LOWRES")) lowres = true;
		if (getenv("FLATS")) detailmode = atoi(getenv("FLATS")) - 1;
		if (getenv("MONO")) vb_stereo = 0;
		if (getenv("ALWAYSRUN")) alwaysrun = 1;
	}
#endif
}

void I_Init(void)
{
	const byte *doompalette;
	unsigned minr = 255, maxr = 0;
	int i;

	doompalette = W_POINTLUMPNUM(W_GetNumForName("PLAYPALS"));
	for (i = 1; i < 256; i++)
	{
		unsigned r = doompalette[i*3], g = doompalette[i*3+1], b = doompalette[i*3+2];
		if (r != g || r != b)
			continue;
		if (r <= minr) { minr = r; COLOR_BLACK = i; }
		if (r > maxr) { maxr = r; COLOR_WHITE = i; }
	}

	vb_init_shades(doompalette);
	I_SetPalette(doompalette);
}

/* ------------------------------------------------------------------------ */
/* time */

int I_GetTime(void)
{
	return mars_vblank_count;
}



int I_GetFRTCounter(void)
{
	return vb_hal_frt();
}

int Mars_FRTCounter2Msec(int c)
{
	return c / 50; /* 20us units */
}

/* ------------------------------------------------------------------------ */
/* controls */

int I_ReadControls(void)
{
	unsigned k = vb_hal_read_pad();
	int b = 0;

	if (k & K_LU) b |= BT_UP | BT_MOVEUP;
	if (k & K_LD) b |= BT_DOWN | BT_MOVEDOWN;
	if (k & K_LL) b |= BT_LEFT | BT_MOVELEFT;
	if (k & K_LR) b |= BT_RIGHT | BT_MOVERIGHT;
	/* run, and BT_C: the automap follows the player. Always run (in
	   levels only, so that letting go of the button doesn't skip an
	   intermission) makes the button walk */
	{
		extern int (*mltick)(void);
		int run = (k & K_RL) != 0;
		if (run)
			b |= BT_C;
		if (alwaysrun && mltick == P_Ticker)
			run = !run;
		if (run)
			b |= BT_SPEED;
	}
	if (k & K_RU) b |= BT_NWEAPN;
	if (k & K_RD) b |= BT_PWEAPN;
	if (k & K_A)  b |= BT_A | BT_ATTACK;
	if (k & K_B)  b |= BT_B | BT_USE;
	/* X, Y, Z: the 32X buttons of the god mode cheat (paused: X Y Z Up) */
	if (k & K_LT) b |= BT_STRAFELEFT | BT_X;
	if (k & K_RT) b |= BT_STRAFERIGHT | BT_Y;
	if (k & K_RR) b |= BT_Z;
	if (k & K_STA) b |= BT_START;
	if (k & K_SEL) b |= BT_AUTOMAP;

	if ((b & (BT_MOVEUP | BT_MOVEDOWN | BT_SPEED)) == BT_SPEED)
		b |= BT_FASTTURN;
	return b;
}

int I_ReadMouse(int *pmx, int *pmy) { *pmx = *pmy = 0; return 0; }

/* ------------------------------------------------------------------------ */
/* frame pacing */

boolean I_RefreshCompleted(void) { return true; }
boolean I_RefreshLatched(void) { return true; }

volatile unsigned vb_wd;      /* frames since the last flip (vbhal.c's watchdog) */

void I_Update(void)
{
	int ticcount;

	if (ticsperframe < MINTICSPERFRAME)
		ticsperframe = MINTICSPERFRAME;
	else if (ticsperframe > MAXTICSPERFRAME)
		ticsperframe = MAXTICSPERFRAME;

	{
		/* Show fps: average fps over 16 frames, then this frame's time, game
		   logic, 3D view and wait for the display, in ms */
		static int frt_last, acc, nacc, fps10;
		int now = I_GetFRTCounter();
		if (lasttics < 20) {
			acc += now - frt_last;
			if (++nacc == 16) {
				fps10 = 16 * 500000 / acc;
				acc = nacc = 0;
			}
		}
		if (vb_showfps) {
			char buf[64];	/* D_vsnprintf ignores its size argument */
			D_snprintf(buf, sizeof(buf), "%d.%dFPS %dMS L%d R%d W%d", fps10 / 10, fps10 % 10,
				(now - frt_last) / 50, vb_prof[0] / 50, vb_prof[1] / 50, vb_prof[2] / 50);
			I_Print8(0, 0, buf);
		}
		frt_last = now;
		vb_prof[2] = 0;
	}
	vb_flip();
	vb_hal_pad_start();     /* ready when I_ReadControls() asks */

	{
		const int ticwait = (demoplayback || demorecording ? 4 : ticsperframe);
		do {
			ticcount = I_GetTime();
		} while (ticcount - lastticcount < ticwait);
	}

	lasttics = ticcount - lastticcount;
	lastticcount = ticcount;
	if (lasttics > 99) lasttics = 99;
}

void DoubleBufferSetup(void)
{
	int i;
	for (i = 0; i < 2; i++) {
		I_ClearFrameBuffer();
		vb_flip();
	}
}

void UpdateBuffer(void)
{
	vb_flip();
}

/* ------------------------------------------------------------------------ */
/* HUD messages: drawn with the 8x8 font over the view */

#define HUD_NUM_MSGS 2
static struct { const char *msg; int expire; } hud_msgs[HUD_NUM_MSGS];
static int hud_next;

void HUD_AddMessage(const char *msg)
{
	hud_msgs[hud_next].msg = msg;
	hud_msgs[hud_next].expire = 15 * 4;
	hud_next = (hud_next + 1) % HUD_NUM_MSGS;
}

void HUD_Ticker(void)
{
	int i;
	for (i = 0; i < HUD_NUM_MSGS; i++)
		if (hud_msgs[i].expire > 0)
			hud_msgs[i].expire--;
}

void HUD_Init(void)
{
	D_memset(hud_msgs, 0, sizeof(hud_msgs));
	hud_next = 0;
}

void HUD_Drawer(void)
{
	int i, y = 1;
	for (i = 0; i < HUD_NUM_MSGS; i++) {
		int idx = (hud_next + i) % HUD_NUM_MSGS;
		if (hud_msgs[idx].expire > 0 && hud_msgs[idx].msg)
			I_PrintMsg(8, 8 * y++, hud_msgs[idx].msg);
	}
}

void I_DebugScreen(void) { }

/* ------------------------------------------------------------------------ */
/* errors */

void I_Error(char *error, ...)
{
	va_list ap;
	char msg[80];

	va_start(ap, error);
	D_vsnprintf(msg, sizeof(msg), error, ap);
	va_end(ap);

	vb_hal_error(msg);
}

/* ------------------------------------------------------------------------ */
/* main */

#ifdef VB_TIMINGTEST
/* Hardware timing test (make EXTRA=-DVB_TIMINGTEST): the cycles one
   instruction adds to a loop of ten, for loads and stores to each kind of
   memory, mul and branches; then the cycles per instruction of straight
   code loops of 256 to 1536 bytes, which show the instruction cache. */
#define TT_ALU8 "add 1, %0\n\tshl 1, %0\n\tor %0, %0\n\tshr 1, %0\n\tadd 1, %0\n\tmov %0, r10\n\tadd r10, %0\n\tsub r10, %0\n\t"
#define TT(n, ins) __attribute__((noinline)) static int tt_##n(int k, void *w, void *r, void *v) { int a = 0; \
	__asm__ volatile ("1:\n\t" TT_ALU8 ins "add -1, %1\n\tbne 1b" : "+r"(a), "+r"(k) : "r"(w), "r"(r), "r"(v) : "r10", "r11", "r12"); return a; }
TT(0, "") TT(1, "ld.w 0[%2], r11\n\t") TT(2, "ld.w 0[%3], r11\n\t") TT(3, "ld.w 0[%4], r11\n\t")
TT(4, "ld.h 0[%2], r11\n\t") TT(5, "ld.h 0[%3], r11\n\t") TT(6, "ld.h 0[%4], r11\n\t")
TT(7, "ld.b 0[%2], r11\n\t") TT(8, "ld.b 0[%3], r11\n\t") TT(9, "ld.b 0[%4], r11\n\t")
TT(10, "st.w r10, 0[%2]\n\t") TT(11, "st.h r10, 0[%2]\n\t") TT(12, "st.b r10, 0[%2]\n\t")
TT(13, "st.w r10, 0[%4]\n\t") TT(14, "st.h r10, 0[%4]\n\t") TT(15, "st.b r10, 0[%4]\n\t")
TT(16, "ld.w 0[%2], r11\n\tld.w 4[%2], r12\n\t") TT(17, "ld.w 0[%2], r11\n\tadd r11, r12\n\t")
TT(18, "mul r10, r11\n\t") TT(19, "cmp r0, r0\n\tbe 2f\n\tnop\n2:\n\t") TT(20, "cmp r0, r0\n\tbne 2f\n2:\n\t")
#define TL(n) __attribute__((noinline)) static int tl_##n(int k) { int a = 0; \
	__asm__ volatile ("1:\n\t.rept " #n "/2-2\n\tadd 1, %0\n\t.endr\n\tadd -1, %1\n\tbne 1b" : "+r"(a), "+r"(k)); return a; }
TL(256) TL(512) TL(1024) TL(1536)
static int (* const volatile tt_fn[])(int, void *, void *, void *) = { tt_0, tt_1, tt_2, tt_3, tt_4, tt_5, tt_6,
	tt_7, tt_8, tt_9, tt_10, tt_11, tt_12, tt_13, tt_14, tt_15, tt_16, tt_17, tt_18, tt_19, tt_20 };
static const char *const tt_name[] = { "BASE 10 ALU", "LD.W WRAM", "LD.W ROM", "LD.W VRAM", "LD.H WRAM",
	"LD.H ROM", "LD.H VRAM", "LD.B WRAM", "LD.B ROM", "LD.B VRAM", "ST.W WRAM", "ST.H WRAM", "ST.B WRAM",
	"ST.W VRAM", "ST.H VRAM", "ST.B VRAM", "2X LD.W WRAM", "LD.W WRAM+USE", "MUL", "BRANCH TAKEN",
	"BRANCH NOT TAKEN" };
static int (* const volatile tl_fn[])(int) = { tl_256, tl_512, tl_1024, tl_1536 };
static const int tl_size[] = { 256, 512, 1024, 1536 };

/* "NAME   12.34" */
static void tt_fmt(char *b, const char *name, int v100)
{
	int i = 0, d = 0;
	char t[12];
	while (*name) b[i++] = *name++;
	while (i < 18) b[i++] = ' ';
	if (v100 < 0) { b[i++] = '-'; v100 = -v100; }
	do { t[d++] = '0' + v100 % 10; v100 /= 10; } while (v100 || d < 3);
	while (d > 2) b[i++] = t[--d];
	b[i++] = '.';
	b[i++] = t[1]; b[i++] = t[0];
	b[i] = 0;
}

/* vb_hal_frt() moves in whole milliseconds: start on a tick */
static int tt_start(void)
{
	int t0 = vb_hal_frt(), t;
	while ((t = vb_hal_frt()) == t0)
		;
	return t;
}

extern volatile unsigned vb_wd;
static void vb_timingtest(void)
{
	static uint32_t wbuf[8];
	void *w = wbuf, *r = (void *)0x07000000, *v = (void *)(VB_VRAM_PTR + 0x8000);
	const int n = 100000;
	char line[32];
	int i, t, base = 0, y = 1;
	I_Print8(0, 0, "CYCLES PER INSTRUCTION, ROM CODE");
	for (i = 0; i < (int)(sizeof(tt_name) / sizeof(tt_name[0])); i++) {
		int c100;
		t = tt_start();
		tt_fn[i](n, w, r, v);
		t = vb_hal_frt() - t;                       /* 20 us units */
		c100 = (int)((long long)t * 400 * 100 / n);  /* cycles x 100 per loop */
		if (i == 0) base = c100;
		tt_fmt(line, tt_name[i], i == 0 ? c100 : c100 - base);
		I_Print8(0, y++, line);
		vb_wd = 0;      /* no flips here: keep the watchdog quiet */
	}
	I_Print8(0, y++, "CODE LOOP (CYCLES/INSTR)");
	for (i = 0; i < 4; i++) {
		int k = 3000000 / tl_size[i];   /* about 1.5M instructions */
		char nm[12] = "LOOP     B";
		int sz = tl_size[i], j = 8;
		while (sz) { nm[j--] = '0' + sz % 10; sz /= 10; }
		t = tt_start();
		tl_fn[i](k);
		t = vb_hal_frt() - t;
		tt_fmt(line, nm, (int)((long long)t * 400 * 100 / ((long long)k * (tl_size[i] / 2))));
		I_Print8(0, y++, line);
		vb_wd = 0;
	}
	I_Print8(0, y++, "DONE");
	for (;;)
		vb_wd = 0;
}
#endif
#ifndef VBHOST
int main(void)
{

	vb_hal_init();
#ifdef VB_TIMINGTEST
	vb_timingtest();
#endif
	I_Print8(0, 0, "DOOM VB");
	D_DoomMain();
	return 0;
}
#endif
