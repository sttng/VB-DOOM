/* vbhal.c - Virtual Boy hardware layer: display flips, timer, keypad */
#include "doomdef.h"
#include "vbport.h"

extern uint8_t vb_wad_data[];
uint8_t *vb_wadbase = vb_wad_data;

volatile unsigned mars_vblank_count;
static volatile int vb_front;      /* framebuffer pair being displayed */
static volatile int flip_state;    /* 0 idle, 1 requested, 2 VIP clearing new back buffer */

void vb_init_coltable(void);

/* The timer runs at the sound sample rate (its interrupt is vb_timer_isr
   in vbsound.c) and keeps a millisecond count for sub-frame timing. The game
   clock comes from the display's GAMESTART interrupt. */
#define TIMER_RELOAD (VB_SFX_US / 20 - 1)   /* 12 x 20us: 4167 Hz */
volatile unsigned vb_ms;
static unsigned vb_ms_acc;
volatile unsigned vb_gs;           /* display frames */
static volatile unsigned vb_ms_at_gs;

/* hang watchdog: every flip clears it; 15 s without one shows where the CPU
   is (from the interrupt's save area) */
extern volatile unsigned vb_wd;
extern int vb_flips;
#define VB_WD_FRAMES 750        /* 15 s */
static void vb_stuck(const uint32_t *frame);

void vb_vip_isr(uint32_t *frame)
{
	uint16_t p = VIP_INTPND;
	VIP_INTCLR = p;
	if (p & VIP_GAMESTART) {
		if (++vb_wd > VB_WD_FRAMES)
			vb_stuck(frame);
		/* the display's frame clock (50.27 Hz) is the time base: the game's
		   60 Hz count advances 6000/5027 per frame */
		vb_gs++;
		vb_ms_at_gs = vb_ms;
		vb_ms_acc += 6000;
		while (vb_ms_acc >= 5027) {
			vb_ms_acc -= 5027;
			mars_vblank_count++;
		}
		if (flip_state == 1) {
			/* a drawing that starts now makes the VIP show the pair it
			   drew last (the one the CPU rendered into) and clear the
			   other one. Take the pair from the busy flags rather than
			   toggling, so the CPU can never end up rendering into the
			   displayed pair: emulators and the MiSTer core disagree on
			   the state after XPRST. No busy flag: the request came too
			   late for this frame's drawing (or the flag shows later),
			   and the drawing's XPEND below settles it. */
			uint16_t st = VIP_XPSTTS;
			if (st & (XP_F0BSY | XP_F1BSY)) {
				VIP_XPCTRL = 0;
				vb_front = (st & XP_F0BSY) ? 1 : 0;  /* clearing pair 0: pair 1 shown */
				flip_state = 2;
			}
		} else if (flip_state == 2) {
			flip_state = 0;
		}
	}
	if (p & VIP_XPEND) {
		if (flip_state == 1) {
			/* a drawing ran whose start the GAMESTART above didn't see:
			   one swap, and the new back buffer is already clear */
			VIP_XPCTRL = 0;
			vb_front ^= 1;
			flip_state = 0;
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
	/* the zero flag cannot be cleared while the counter still reads 0, which
	   it does when this runs: the interrupt would fire again at once, 2-3
	   times per underflow. Dropping the interrupt enable clears the flag
	   unconditionally. */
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
	/* the VIP is done with the new back buffer as soon as its drawing
	   busy flags drop; don't wait for the XPEND interrupt */
	if (flip_state == 2 && !(VIP_XPSTTS & (XP_F0BSY | XP_F1BSY)))
		flip_state = 0;
	return flip_state != 0;
}
int vb_hal_front(void) { return vb_front; }
unsigned vb_hal_frames(void) { return vb_gs; }

void vb_hal_set_brightness(int a, int b, int c)
{
	VIP_BRTA = a;
	VIP_BRTB = b;
	VIP_BRTC = c;
}

/* The pad is read serially, which takes a while: vb_hal_pad_start() begins
   a read at the end of a frame, and vb_hal_read_pad() at the start of the
   next takes it, usually without waiting */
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
	/* 20us units: display frames (19.89 ms each) plus the timer's
	   milliseconds since the last one */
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

/* The interrupt period is not (reload + 1) ticks on every implementation
   (Mednafen gives one tick more), so count interrupts against the display's
   frame clock and pick the reload that gives the sample rate (12 ticks). */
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

/* the screen for a fatal report: display on, drawing off, all buffers black */
static void vb_fatal_screen(void)
{
	int i;
	__asm__ volatile ("sei");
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

/* code addresses on a stack, oldest call last: the call chain, roughly */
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
	/* the interrupted code's stack: past our save area (72) and the
	   vector's r1 (4) */
	D_snprintf(s, sizeof(s), "SP  %08x", (uint32_t)(frame + 19));
	I_Print8(0, 7, s);
	vb_fatal_stack(frame + 19, 9);
	for (;;)
		;
}

void vb_hal_error(const char *msg)
{
	int i;
	__asm__ volatile ("sei");
	/* show the message on both buffers */
	VIP_XPCTRL = 0;
	for (i = 0; i < 2; i++) {
		uint8_t *l = VB_VRAM_PTR + (i ? VB_FB_L1 : VB_FB_L0);
		uint8_t *r = VB_VRAM_PTR + (i ? VB_FB_R1 : VB_FB_R0);
		D_memset(l, 0, VB_FB_SIZE);
		D_memset(r, 0, VB_FB_SIZE);
		vb_back_l = l; vb_back_r = r;
		I_Print8(0, 10, "I_Error:");
		I_Print8(0, 12, msg);
	}
	for (;;)
		;
}

/* newlib hooks (nothing here should actually be reached) */
void _exit(int c) { vb_hal_error("exit"); for (;;) ; }
int kill(int pid, int sig) { return -1; }
int getpid(void) { return 1; }
void *sbrk(int incr) { vb_hal_error("sbrk"); return (void *)-1; }

/* cart SRAM: 8-bit wide, one byte per 16-bit address */
void Mars_ReadSRAM(uint8_t *buffer, int offset, int len)
{
	volatile uint8_t *s = (volatile uint8_t *)VB_SRAM + offset * 2;
	while (len-- > 0) { *buffer++ = *s; s += 2; }
}

void Mars_WriteSRAM(const uint8_t *buffer, int offset, int len)
{
	volatile uint8_t *s = (volatile uint8_t *)VB_SRAM + offset * 2;
	while (len-- > 0) { *s = *buffer++; s += 2; }
}

void I_WriteU32SRAM(int offset, uint32_t val)
{
	uint8_t b[4] = { val >> 24, val >> 16, val >> 8, val };
	Mars_WriteSRAM(b, offset, 4);
}

