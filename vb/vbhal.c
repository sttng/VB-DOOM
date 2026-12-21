/* vbhal.c - Virtual Boy hardware: flips, timers, keypad, error screens, SRAM */
#include "doomdef.h"
#include "vbport.h"

extern uint8_t vb_wad_data[];
uint8_t *vb_wadbase = vb_wad_data;

volatile unsigned vb_vblank_count;
static volatile int vb_front;      /* framebuffer pair being displayed */
static volatile int flip_state;    /* 0 idle, 1 requested, 2 VIP clearing the new back pair */

void vb_init_coltable(void);

/* The game clock is the display's GAMESTART interrupt. The timer's interrupt
   (vb_timer_isr, vbsound.c) plays sound and keeps a millisecond count for
   timing within a frame. */
#define TIMER_RELOAD (VB_SFX_US / 20 - 1)   /* 12 x 20us: 4167 Hz */
static unsigned vb_ms_acc;
volatile unsigned vb_gs;           /* display frames */
static volatile unsigned vb_ms_at_gs;

/* hang watchdog: flips (and link play's waits) clear it; after 15 s it
   shows where the CPU is */
extern volatile unsigned vb_wd;
extern int vb_flips;
#define VB_WD_FRAMES 750        /* 15 s */
static void vb_stuck(const uint32_t *frame);

/* Fades (vb_hal_fade): a step every display frame, the brightness on a
   square curve of the level (0..256), so the dark end doesn't jump. A fade
   that waits for a flip starts in the frame that shows the new pair. */
static volatile int fade_state;     /* 0 none, 1 waits for a flip, 2 starts, 3 runs */
static volatile int fade_to, fade_n;
static int fade_cur = 256, fade_from, fade_pos;
static int flip_shown;              /* a new pair shows from this frame */

static int bright = 32;             /* vb_hal_set_brightness: 32 normal */

static ATTR_LATE_CODE void fade_apply(int l)
{
	const int c = (l * l) >> 8;
	VIP_BRTA = (bright * c) >> 8;
	VIP_BRTB = (bright * 2 * c) >> 8;
	VIP_BRTC = (bright * c) >> 8;
}

/* out of line, with the rarely run code: the interrupt keeps its size */
static ATTR_LATE_CODE void fade_frame(void)
{
	if (fade_state == 1 && flip_shown)
		fade_state = 2;
	flip_shown = 0;
	if (fade_state == 2) {
		fade_from = fade_cur;
		fade_pos = 0;
		fade_state = 3;
	}
	if (fade_state == 3) {
		if (++fade_pos >= fade_n) {
			fade_cur = fade_to;
			fade_state = 0;
		} else
			fade_cur = fade_from + (fade_to - fade_from) * fade_pos / fade_n;
		fade_apply(fade_cur);
	}
}

ATTR_LATE_CODE void vb_hal_fade(int to, int frames, int atflip)
{
	fade_state = 0;
	fade_to = to;
	fade_n = frames;
	fade_state = atflip ? 1 : 2;
}

int vb_hal_fading(void) { return fade_state != 0; }

void vb_vip_isr(uint32_t *frame)
{
	uint16_t p = VIP_INTPND;
	VIP_INTCLR = p;
	if (p & VIP_GAMESTART) {
		if (++vb_wd > VB_WD_FRAMES)
			vb_stuck(frame);
		/* the game's 60 Hz count advances 6000/5027 per display frame
		   (50.27 Hz) */
		vb_gs++;
		vb_ms_at_gs = vb_ms;
		vb_ms_acc += 6000;
		while (vb_ms_acc >= 5027) {
			vb_ms_acc -= 5027;
			vb_vblank_count++;
		}
		if (flip_state == 1) {
			/* a drawing that starts now shows the pair the CPU rendered
			   into and clears the other. The busy flags, not a toggle, say
			   which (emulators and the MiSTer core differ after XPRST). No
			   busy flag: too late for this frame (or the flag shows
			   later); XPEND below settles it. */
			uint16_t st = VIP_XPSTTS;
			if (st & (XP_F0BSY | XP_F1BSY)) {
				VIP_XPCTRL = 0;
				vb_front = (st & XP_F0BSY) ? 1 : 0;  /* clearing pair 0: pair 1 shown */
				flip_state = 2;
				flip_shown = 1;
			}
		} else if (flip_state == 2) {
			flip_state = 0;
		}
		if (fade_state | flip_shown)
			fade_frame();
	}
	if (p & VIP_XPEND) {
		if (flip_state == 1) {
			/* a drawing ran whose start GAMESTART didn't see: one swap,
			   the new back pair already clear */
			VIP_XPCTRL = 0;
			vb_front ^= 1;
			flip_state = 0;
			flip_shown = 1;     /* the next frame shows it */
		} else if (flip_state == 2)
			flip_state = 0;
	}
}

void vb_null_isr(uint32_t *frame) { (void)frame; }

static void clear_vram(unsigned from, unsigned to)
{
	volatile uint32_t *p = (volatile uint32_t *)(VB_VRAM_PTR + from);
	volatile uint32_t *e = (volatile uint32_t *)(VB_VRAM_PTR + to);
	while (p < e) *p++ = 0;
}

void vb_hal_init(void)
{
	VSU_SSTOP = 1;	/* silence whatever the sound unit powers up with */
	VIP_INTENB = 0;
	VIP_INTCLR = 0xffff;
	VIP_DPCTRL = DP_DPRST;
	VIP_XPCTRL = XP_XPRST;

	HW_WCR = 1;  /* 1 wait state ROM */

	clear_vram(0x00000, 0x20000);           /* framebuffers + chars */
	clear_vram(0x20000, 0x3D800);           /* bgmaps (zone lives here) */
	clear_vram(0x3D800, 0x3DC00);           /* worlds */
	*(volatile uint16_t *)(VB_VRAM_PTR + VB_WORLD + 31 * 32) = 0x0040; /* END */

	vb_init_coltable();
	VIP_BRTA = 32;
	VIP_BRTB = 64;
	VIP_BRTC = 32;
	VIP_GPLT(0) = VIP_GPLT(1) = VIP_GPLT(2) = VIP_GPLT(3) = 0xE4;
	VIP_JPLT(0) = VIP_JPLT(1) = VIP_JPLT(2) = VIP_JPLT(3) = 0xE4;
	VIP_BKCOL = 0;
	VIP_FRMCYC = 0;

	vb_front = 0;
	flip_state = 0;

	VIP_INTENB = VIP_GAMESTART | VIP_XPEND;
	VIP_DPCTRL = DP_DISP | DP_SYNCE | DP_RE;

	HW_TCR = 0;
	HW_TLR = TIMER_RELOAD & 0xff;
	HW_THR = TIMER_RELOAD >> 8;
	/* the zero flag can't be cleared while the counter reads 0, as it does
	   here (the interrupt would fire 2-3 times per underflow); turning the
	   interrupt off clears it */
	HW_TCR = T_ENB | T_CLKSEL;
	HW_TCR = T_ENB | T_INTENB | T_CLKSEL;

	__asm__ volatile ("cli");
}

void vb_hal_flip_request(void)
{
	flip_state = 1;
	VIP_XPCTRL = XP_XPEN;
}

int vb_hal_flip_busy(void)
{
	/* the new back pair is ready when the busy flags drop, before XPEND */
	if (flip_state == 2 && !(VIP_XPSTTS & (XP_F0BSY | XP_F1BSY)))
		flip_state = 0;
	return flip_state != 0;
}
int vb_hal_front(void) { return vb_front; }
unsigned vb_hal_frames(void) { return vb_gs; }

/* the brightness (32 normal) at the fade's level; a running fade takes it
   from its next step */
void vb_hal_set_brightness(int level)
{
	bright = level;
	if (!fade_state)
		fade_apply(fade_cur);
}

/* The pad is read serially, which takes a while: vb_hal_pad_start() starts
   a read at the end of a frame, vb_hal_read_pad() takes it at the start of
   the next */
static int pad_started;
void vb_hal_pad_start(void)
{
	HW_SCR = S_INTDIS | S_HW;
	pad_started = 1;
}

unsigned vb_hal_read_pad(void)
{
	if (!pad_started)
		HW_SCR = S_INTDIS | S_HW;
	pad_started = 0;
	while (HW_SCR & S_STAT)
		;
	return (HW_SDHR << 8) | HW_SDLR;
}

int vb_hal_frt(void)
{
	/* 20 us units: display frames (19.89 ms) plus the milliseconds since */
	unsigned g, m;
	do {
		g = vb_gs;
		m = vb_ms - vb_ms_at_gs;
	} while (g != vb_gs);
	m *= 50;
	if (m > 994)
		m = 994;
	return g * 995 + m;
}

/* The interrupt period isn't reload + 1 ticks everywhere (Mednafen: one
   more), so time the interrupts against the display and pick the reload
   that gives 12 ticks. */
int vb_timer_calibrate(void)
{
	extern unsigned vb_irq_us(void);
	static int reload = TIMER_RELOAD;
	unsigned g, t0, t1, ticks;
	int i, r;

	for (i = 0; i < 2; i++) {
		g = vb_gs;
		while (vb_gs == g) ;
		g = vb_gs;
		t0 = vb_irq_us();
		while (vb_gs - g < 8) ;
		t1 = vb_irq_us();
		if (t1 == t0)
			break;
		/* vb_irq_us() advances VB_SFX_US per interrupt; 8 frames are 159143 us */
		ticks = (159143u * (VB_SFX_US / 2) / (t1 - t0) + 5) / 10;	/* ticks per interrupt */
		r = reload - ((int)ticks - (TIMER_RELOAD + 1));
		if (r == reload || r < TIMER_RELOAD - 2 || r > TIMER_RELOAD)
			break;
		reload = r;
		HW_TCR = T_CLKSEL;
		HW_TLR = r;
		HW_THR = 0;
		HW_TCR = T_ENB | T_CLKSEL;
		HW_TCR = T_ENB | T_INTENB | T_CLKSEL;
	}
	return reload;
}

/* error report screen: sound off, VIP drawing off, normal brightness, all
   framebuffers black */
static void vb_fatal_screen(void)
{
	int i;
	__asm__ volatile ("sei");
	VSU_SSTOP = 1;          /* or the last notes hold */
	VIP_INTENB = 0;
	VIP_XPCTRL = 0;
	vb_init_coltable();
	VIP_BRTA = 32; VIP_BRTB = 64; VIP_BRTC = 32;
	VIP_GPLT(0) = VIP_JPLT(0) = 0xE4;
	VIP_DPCTRL = DP_DISP | DP_SYNCE | DP_RE;
	for (i = 0; i < 4; i++) {
		static const unsigned fb[4] = { VB_FB_L0, VB_FB_R0, VB_FB_L1, VB_FB_R1 };
		volatile uint32_t *q = (volatile uint32_t *)(VB_VRAM_PTR + fb[i]);
		int k;
		for (k = 0; k < VB_FB_SIZE / 4; k++)
			q[k] = 0;
	}
	vb_flips = 0;           /* I_Print8: onto every buffer */
}

/* code addresses on the stack, oldest last: roughly the call chain */
static void vb_fatal_stack(const uint32_t *sp, int row)
{
	char s[40];
	int i, n = 0;
	if (((uint32_t)sp >> 16) != 0x0500)
		return;
	for (i = 0; i < 96 && n < 9 && (uint32_t)(sp + i) < 0x05010000; i++) {
		const uint32_t v = sp[i];
		if ((v >> 24) == 0x07 || (v >> 16) == 0x0500 && (v & 0xffff) < 0x4000) {
			D_snprintf(s, sizeof(s), "%08x", v);
			I_Print8(2 + (n % 3) * 9, row + n / 3, s);
			n++;
		}
	}
}

void vb_fatal(uint32_t ecr, uint32_t eipc, uint32_t fepc, uint32_t *sp)
{
	char s[40];
	vb_fatal_screen();
	I_Print8(0, 3, "CPU EXCEPTION");
	D_snprintf(s, sizeof(s), "ECR %08x", ecr);
	I_Print8(0, 5, s);
	D_snprintf(s, sizeof(s), "PC  %08x", eipc);
	I_Print8(0, 6, s);
	D_snprintf(s, sizeof(s), "FPC %08x", fepc);
	I_Print8(0, 7, s);
	D_snprintf(s, sizeof(s), "SP  %08x", (uint32_t)sp);
	I_Print8(0, 8, s);
	vb_fatal_stack(sp, 10);
	for (;;)
		;
}

static void vb_stuck(const uint32_t *frame)
{
	char s[40];
	uint32_t pc;
	__asm__ volatile ("stsr sr0, %0" : "=r"(pc));
	vb_fatal_screen();
	I_Print8(0, 3, "NO FRAME FOR 15 S");
	D_snprintf(s, sizeof(s), "PC  %08x", pc);
	I_Print8(0, 5, s);
	D_snprintf(s, sizeof(s), "LP  %08x", frame[16]);
	I_Print8(0, 6, s);
	/* the interrupted code's stack: past the save area (72) and r1 (4) */
	D_snprintf(s, sizeof(s), "SP  %08x", (uint32_t)(frame + 19));
	I_Print8(0, 7, s);
	vb_fatal_stack(frame + 19, 9);
	for (;;)
		;
}

void vb_hal_error(const char *msg)
{
	vb_fatal_screen();
	I_Print8(0, 10, "I_Error:");
	I_Print8(0, 12, msg);
	for (;;)
		;
}

/* newlib hooks (never reached) */
void _exit(int c) { vb_hal_error("exit"); for (;;) ; }
int kill(int pid, int sig) { return -1; }
int getpid(void) { return 1; }
void *sbrk(int incr) { vb_hal_error("sbrk"); return (void *)-1; }

/* cart SRAM: 8 bits wide, a byte at every even address */
void I_ReadSRAM(uint8_t *buffer, int offset, int len)
{
	volatile uint8_t *s = (volatile uint8_t *)VB_SRAM + offset * 2;
	while (len-- > 0) { *buffer++ = *s; s += 2; }
}

void I_WriteSRAM(const uint8_t *buffer, int offset, int len)
{
	volatile uint8_t *s = (volatile uint8_t *)VB_SRAM + offset * 2;
	while (len-- > 0) { *s = *buffer++; s += 2; }
}

